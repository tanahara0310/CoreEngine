#include "pch.h"
#include "UpscalingPanel.h"

#ifdef CORE_EDITOR
#include "Editor/ImGui/CVarPanel.h"
#include "Editor/ImGui/ImGuiAll.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Upscaling/Upscaling.h"

#include <iterator>
#endif

namespace CoreEngine
{
#ifdef CORE_EDITOR
    namespace
    {
        /// @brief 方式の名前（UpscaleMethod の値の順）
        constexpr const char* kMethodNames[] = {
            "使わない", "自動", "DLSS（NVIDIA の GPU 用）", "FSR（どの GPU でも）", "引き伸ばすだけ（比べる用）" };
        /// @brief 画質の名前（UpscaleQuality の値の順）
        constexpr const char* kQualityNames[] = {
            "等倍（輪郭をなめらかにするだけ）", "高画質（1.5 倍に広げる）", "バランス（1.7 倍に広げる）", "速さ優先（2 倍に広げる）" };
        /// @brief 確かめの表示の名前（UpscaleDebugView の値の順）
        constexpr const char* kDebugViewNames[] = {
            "通常", "物の動き", "前の絵をずらして重ねた差", "広げる前の絵", "DLSS へ渡す：面の色", "DLSS へ渡す：映り込みの強さ",
            "DLSS へ渡す：法線", "DLSS へ渡す：粗さ", "DLSS へ渡す：映り込みの距離" };

        /// @brief 影と映り込みのざらつき取りを DLSS に任せるかの行
        void DrawRayReconstruction(UpscaleMethod active)
        {
            const bool canUse = active == UpscaleMethod::DLSS && Upscaling::IsRayReconstructionAvailable();
            ImGui::BeginDisabled(!canUse);
            CVarUI::DrawRow(&UpscaleCVars::RayReconstruction, "影と映り込みも任せる");
            ImGui::EndDisabled();
            if (active != UpscaleMethod::DLSS) {
                ImGui::TextDisabled("影と映り込みを任せられるのは、DLSS で動いている間だけです");
            } else if (!canUse) {
                ImGui::TextWrapped("この PC では、影と映り込みを DLSS に任せられません（理由はログにあります）");
            } else if (UpscaleCVars::RayReconstruction.Get()) {
                ImGui::TextWrapped("レイトレーシングの影と映り込みのざらつき取り（Ray Reconstruction）も DLSS が行います。"
                    "GPU が重くなり、「くっきりさせる強さ」は効きません");
            }
        }
    }

    void UpscalingPanel::Draw(const GraphicsCore* graphics)
    {
        ImGui::PushID("Upscaling");
        ImGui::TextWrapped("画面より小さく描いて、何枚も重ねて画面の大きさに戻します。光・反射・照り返しが、描く画素の数だけ軽くなります");
        CVarUI::DrawEnumRow(&UpscaleCVars::Method, "方式", kMethodNames, static_cast<int>(std::size(kMethodNames)));

        const UpscaleMethod active = Upscaling::GetActiveMethod();
        const bool isOff = active == UpscaleMethod::Off;
        ImGui::BeginDisabled(isOff);
        CVarUI::DrawEnumRow(&UpscaleCVars::Quality, "画質", kQualityNames, static_cast<int>(std::size(kQualityNames)));
        ImGui::BeginDisabled(Upscaling::IsRayReconstructionActive());
        CVarUI::DrawRow(&UpscaleCVars::Sharpness, "くっきりさせる強さ", "%.2f");
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        DrawRayReconstruction(active);

        if (!isOff && graphics) {
            const char* const name = active == UpscaleMethod::DLSS ? "DLSS" : active == UpscaleMethod::FSR ? "FSR" : "引き伸ばすだけ";
            ImGui::TextDisabled("今は %s・%d×%d で描いて %d×%d に広げています", name, graphics->GetRenderWidth(),
                graphics->GetRenderHeight(), graphics->GetClientWidth(), graphics->GetClientHeight());
        }
        const bool isDlssChosen = UpscaleCVars::Method.Get() == static_cast<int>(UpscaleMethod::DLSS);
        if (isDlssChosen && active != UpscaleMethod::DLSS) {
            ImGui::TextWrapped("この PC では DLSS を使えないので、FSR で動かしています（理由はログにあります）");
        }

        if (ImGui::CollapsingHeader("詳細設定")) {
            CVarUI::DrawRow(&UpscaleCVars::MipBias, "模様の細かさの調整", "%.2f");
            CVarUI::DrawEnumRow(&UpscaleCVars::DebugView, "確かめの表示", kDebugViewNames,
                static_cast<int>(std::size(kDebugViewNames)));
            if (ImGui::Button("前の絵を捨てる")) {
                Upscaling::ResetHistory();
            }
            ImGui::SameLine();
            if (ImGui::Button("デフォルトに戻す")) {
                CVarUI::ResetTree("r.Upscale");
            }
        }
        ImGui::PopID();
    }
#else
    void UpscalingPanel::Draw(const GraphicsCore*) {}
#endif
}
