#include "pch.h"
#include "Upscaling.h"

#include <algorithm>
#include <iterator>

namespace CoreEngine
{
    namespace
    {
        /// @brief UpscaleQuality ごとの、広げる倍率
        constexpr float kUpscaleRatios[] = { 1.0f, 1.5f, 1.7f, 2.0f };
    }

    namespace UpscaleCVars
    {
        CVar<int> Method{ "r.Upscale.Method", static_cast<int>(UpscaleMethod::Off),
            "超解像の方式（0 = 切・1 = 自動・2 = DLSS・3 = FSR・4 = 引き伸ばすだけ）。小さく描いた絵を何枚も重ねて、画面の大きさに戻す",
            CVarRange{ 0.0f, 4.0f } };
        CVar<int> Quality{ "r.Upscale.Quality", static_cast<int>(UpscaleQuality::Quality),
            "超解像の倍率（0 = 等倍・1 = 高画質 1.5 倍・2 = バランス 1.7 倍・3 = 速さ優先 2 倍）。大きいほど軽く、粗くなる",
            CVarRange{ 0.0f, 3.0f } };
    }

    UpscaleMethod Upscaling::GetActiveMethod()
    {
        const auto method = static_cast<UpscaleMethod>(UpscaleCVars::Method.Get());
        return method == UpscaleMethod::Stretch ? method : UpscaleMethod::Off;
    }

    float Upscaling::GetRenderScale()
    {
        const int last = static_cast<int>(std::size(kUpscaleRatios)) - 1;
        return 1.0f / kUpscaleRatios[std::clamp(UpscaleCVars::Quality.Get(), 0, last)];
    }
}
