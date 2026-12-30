#include "pch.h"
#include "Upscaling.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>
#include <utility>

namespace CoreEngine
{
    namespace
    {
        /// @brief UpscaleQuality ごとの、広げる倍率
        constexpr float kUpscaleRatios[] = { 1.0f, 1.5f, 1.7f, 2.0f };

        constexpr float kJitterSamplesPerPixel = 8.0f; ///< 画面の 1 画素あたりの、ずらす位置の数
        constexpr float kTemporalLodOffset = -1.0f;    ///< 前の絵を重ねる分だけ、さらに細かい絵を読む
        constexpr uint32_t kMinRayReconstructionJitterSamples = 32; ///< Ray Reconstruction が要る、ずらす位置の数の下限

        bool sResetRequested = false;

        std::function<bool()> sDlssProbe;    ///< DLSS が使えるかを確かめる関数
        std::optional<bool> sIsDlssAvailable; ///< DLSS が使えるか（空 = まだ確かめていない）
        std::function<bool()> sRayReconstructionProbe;     ///< Ray Reconstruction が使えるかを確かめる関数
        std::optional<bool> sIsRayReconstructionAvailable; ///< Ray Reconstruction が使えるか（空 = まだ確かめていない）
        bool sIsRayReconstructionActive = false;           ///< このフレームで使うか

        float GetUpscaleRatio()
        {
            const int last = static_cast<int>(std::size(kUpscaleRatios)) - 1;
            return kUpscaleRatios[std::clamp(UpscaleCVars::Quality.Get(), 0, last)];
        }
    }

    namespace UpscaleCVars
    {
        CVar<int> Method{ "r.Upscale.Method", static_cast<int>(UpscaleMethod::Off),
            "超解像の方式（0 = 切・1 = 自動・2 = DLSS・3 = FSR・4 = 引き伸ばすだけ）。小さく描いた絵を何枚も重ねて、画面の大きさに戻す",
            CVarRange{ 0.0f, 4.0f } };
        CVar<int> Quality{ "r.Upscale.Quality", static_cast<int>(UpscaleQuality::Quality),
            "超解像の倍率（0 = 等倍・1 = 高画質 1.5 倍・2 = バランス 1.7 倍・3 = 速さ優先 2 倍）。大きいほど軽く、粗くなる",
            CVarRange{ 0.0f, 3.0f } };
        CVar<float> Sharpness{ "r.Upscale.Sharpness", 0.3f,
            "超解像の仕上げで、くっきりさせる強さ（0 = 掛けない・1 = 最強）",
            CVarRange{ 0.0f, 1.0f } };
        CVar<float> MipBias{ "r.Upscale.MipBias", 0.0f,
            "超解像を使う間、模様の細かさに足す値。細かい模様がちらつくときは + にする",
            CVarRange{ -2.0f, 2.0f } };
        CVar<bool> RayReconstruction{ "r.Upscale.RayReconstruction", false,
            "レイトレの影と映り込みのざらつき取りを DLSS（Ray Reconstruction）に任せる。方式が DLSS で動いているときだけ効く" };
        CVar<int> DebugView{ "r.Upscale.DebugView", static_cast<int>(UpscaleDebugView::None),
            "確かめの表示（0 = なし・1 = 物の動き・2 = 前の絵を動きの分だけずらして、今の絵との差を見せる・3 = 広げる前の絵・"
            "4〜8 = ざらつき取りを DLSS に任せている間に渡す、面の色・映り込みの強さ・法線・粗さ・映り込みの距離）",
            CVarRange{ 0.0f, 8.0f } };
    }

    UpscaleMethod Upscaling::GetActiveMethod()
    {
        const auto method = static_cast<UpscaleMethod>(UpscaleCVars::Method.Get());
        switch (method) {
        case UpscaleMethod::Auto:
        case UpscaleMethod::DLSS:
            return IsAvailable(UpscaleMethod::DLSS) ? UpscaleMethod::DLSS : UpscaleMethod::FSR;
        case UpscaleMethod::FSR:
        case UpscaleMethod::Stretch:
            return method;
        default:
            return UpscaleMethod::Off;
        }
    }

    bool Upscaling::IsAvailable(UpscaleMethod method)
    {
        if (method != UpscaleMethod::DLSS) {
            return true;
        }
        if (!sIsDlssAvailable && sDlssProbe) {
            sIsDlssAvailable = sDlssProbe();
        }
        return sIsDlssAvailable.value_or(false);
    }

    void Upscaling::SetDlssProbe(std::function<bool()> probe)
    {
        sDlssProbe = std::move(probe);
        sIsDlssAvailable.reset();
    }

    void Upscaling::DisableDlss()
    {
        sIsDlssAvailable = false;
    }

    bool Upscaling::IsRayReconstructionAvailable()
    {
        if (!IsAvailable(UpscaleMethod::DLSS)) {
            return false;
        }
        if (!sIsRayReconstructionAvailable && sRayReconstructionProbe) {
            sIsRayReconstructionAvailable = sRayReconstructionProbe();
        }
        return sIsRayReconstructionAvailable.value_or(false);
    }

    void Upscaling::SetRayReconstructionProbe(std::function<bool()> probe)
    {
        sRayReconstructionProbe = std::move(probe);
        sIsRayReconstructionAvailable.reset();
        sIsRayReconstructionActive = false;
    }

    void Upscaling::DisableRayReconstruction()
    {
        sIsRayReconstructionAvailable = false;
    }

    bool Upscaling::WantsRayReconstruction()
    {
        return UpscaleCVars::RayReconstruction.Get() && GetActiveMethod() == UpscaleMethod::DLSS
            && IsRayReconstructionAvailable();
    }

    bool Upscaling::IsRayReconstructionActive()
    {
        return sIsRayReconstructionActive;
    }

    void Upscaling::SetRayReconstructionActive(bool isActive)
    {
        sIsRayReconstructionActive = isActive;
    }

    bool Upscaling::IsTemporal()
    {
        const UpscaleMethod method = GetActiveMethod();
        return method == UpscaleMethod::DLSS || method == UpscaleMethod::FSR;
    }

    float Upscaling::GetRenderScale()
    {
        return 1.0f / GetUpscaleRatio();
    }

    uint32_t Upscaling::GetJitterSampleCount()
    {
        const float ratio = GetUpscaleRatio();
        const auto count = static_cast<uint32_t>(std::ceil(kJitterSamplesPerPixel * ratio * ratio));
        return IsRayReconstructionActive() ? (std::max)(count, kMinRayReconstructionJitterSamples) : count;
    }

    float Upscaling::GetTextureLodBias()
    {
        if (GetActiveMethod() == UpscaleMethod::Off) {
            return 0.0f;
        }
        const float temporal = IsTemporal() ? kTemporalLodOffset - std::log2(GetUpscaleRatio()) : 0.0f;
        return temporal + UpscaleCVars::MipBias.Get();
    }

    float Upscaling::GetPixelFootprintScale()
    {
        return IsTemporal() ? GetRenderScale() : 1.0f;
    }

    void Upscaling::ResetHistory()
    {
        sResetRequested = true;
    }

    bool Upscaling::ConsumeResetRequest()
    {
        return std::exchange(sResetRequested, false);
    }
}
