#include "pch.h"
#include "Editor/Inspector/ComponentInspectors.h"
#include "DDGIEditor.h"

#include "EngineSystem/EngineSystem.h"
#include "Graphics/RayTracing/Effect/RTEffectSet.h"
#include "Graphics/RayTracing/GI/RTDynamicDiffuseGI.h"
#include "Graphics/Render/RenderDomainContext.h"
#include "Utility/CVar/CVar.h"
#include "Utility/CVar/CVarRegistry.h"

#ifdef CORE_EDITOR
#include "Editor/ImGui/CVarPanel.h"
#include "Editor/ImGui/ImGuiAll.h"
#include <iterator>
#endif

namespace CoreEngine {

    namespace {
        /// @brief この設定を持つコンポーネントの型名
        constexpr const char* kComponentTypeName = "DynamicDiffuseGI";
        constexpr const char* kCVarPrefix = "r.DDGI";

#ifdef CORE_EDITOR
        ICVar* FindCVar(const char* name)
        {
            return CVarRegistry::Get().Find(name);
        }
#endif
    }

    void DDGIEditor::Initialize(EngineSystem& engine)
    {
        engine_ = &engine;
#ifdef CORE_EDITOR
        // シーンに置かれたコンポーネントのインスペクタとして中身を描く
        inspector_ = Editor::ComponentInspectors::Register(kComponentTypeName, {
            .displayName = "照り返し（GI）",
            .drawBody = [this](IComponent&) { DrawContent(); return false; },
            });
#endif
    }

    void DDGIEditor::DrawContent()
    {
#ifdef CORE_EDITOR
        ImGui::PushID("DynamicDiffuseGI");

        // レイトレーシングが使えないと、入れても空の光で照らしたまま
        const RTDynamicDiffuseGI* gi = FindEffect();
        if (!gi || !gi->IsInitialized()) {
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f),
                "レイトレーシングが使えないため、照り返しは動きません（空の光で照らします）");
            UI::Separator();
        }

        CVar<bool>& enabledCVar = RTDynamicDiffuseGI::EnabledCVar();
        bool enabled = enabledCVar.Get();
        if (ImGui::Checkbox("照り返しを使う", &enabled)) {
            enabledCVar.Set(enabled);
        }
        if (gi && gi->IsInitialized() && enabled) {
            const RayTracingDispatchInfo& info = gi->GetDispatchInfo();
            if (info.status == RayTracingDispatchStatus::Dispatched) {
                ImGui::TextDisabled("このフレームに測った点 %u 個・1 点 %u 本", info.height, info.width);
            }
        }

        // 覆う広さは、段ごとに点の間隔 × 点の数
        const DDGISettings& settings = gi ? gi->GetSettings() : DDGISettings{};
        float spacing = settings.probeSpacing;
        for (int cascade = 1; cascade < settings.cascadeCount; ++cascade) {
            spacing *= settings.cascadeRatio;
        }
        ImGui::TextDisabled("覆う広さ：近い段 %.0f × %.0f × %.0f m・いちばん遠い段 %.0f × %.0f × %.0f m",
            settings.probeSpacing * RTDynamicDiffuseGI::kProbeCountX,
            settings.probeSpacing * RTDynamicDiffuseGI::kProbeCountY,
            settings.probeSpacing * RTDynamicDiffuseGI::kProbeCountZ,
            spacing * RTDynamicDiffuseGI::kProbeCountX,
            spacing * RTDynamicDiffuseGI::kProbeCountY,
            spacing * RTDynamicDiffuseGI::kProbeCountZ);

        UI::Separator();
        CVarUI::DrawRow(FindCVar("r.DDGI.Intensity"), "強さ", "%.2f");
        CVarUI::DrawRow(FindCVar("r.DDGI.Volume.Spacing"), "近い段の点の間隔", "%.2f m");
        CVarUI::DrawRow(FindCVar("r.DDGI.Volume.Cascades"), "段の数");
        CVarUI::DrawRow(FindCVar("r.DDGI.Volume.CascadeRatio"), "外の段の間隔の倍率", "%.1f");
        CVarUI::DrawRow(FindCVar("r.DDGI.RaysPerProbe"), "1 点のレイの本数");
        CVarUI::DrawRow(FindCVar("r.DDGI.HalfResolution"), "半分の解像度で読む");
        CVarUI::DrawRow(FindCVar("r.DDGI.CatchUp.Frames"), "光が変わったら追いつくフレーム");

        UI::Separator();
        CVarUI::DrawRow(FindCVar("r.DDGI.Debug.Probes"), "点を球で描く");
        static const char* const kViewNames[] = { "通常", "照り返しだけ", "読んでいる段" };
        CVarUI::DrawEnumRow(FindCVar("r.DDGI.Debug.View"), "画面の表示", kViewNames,
            static_cast<int>(std::size(kViewNames)));

        UI::Separator();
        if (ImGui::CollapsingHeader("詳細設定")) {
            CVarUI::DrawTree(kCVarPrefix);

            UI::Separator();
            if (ImGui::Button("デフォルトに戻す")) {
                CVarUI::ResetTree(kCVarPrefix);
            }
        }

        ImGui::PopID();
#endif // CORE_EDITOR
    }

    const RTDynamicDiffuseGI* DDGIEditor::FindEffect() const
    {
        RenderDomainContext* domain = engine_ ? engine_->GetRenderDomainContext() : nullptr;
        return domain ? domain->GetRTEffects().Find<RTDynamicDiffuseGI>() : nullptr;
    }
}
