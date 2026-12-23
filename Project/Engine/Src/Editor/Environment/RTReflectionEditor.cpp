#include "pch.h"
#include "Editor/Inspector/ComponentInspectors.h"
#include "RTReflectionEditor.h"

#include "EngineSystem/EngineSystem.h"
#include "Graphics/RayTracing/Effect/RTEffectSet.h"
#include "Graphics/RayTracing/Reflection/RTReflection.h"
#include "Graphics/Render/RenderDomainContext.h"
#include "Utility/CVar/CVar.h"
#include "Utility/CVar/CVarRegistry.h"

#ifdef CORE_EDITOR
#include "Editor/ImGui/CVarPanel.h"
#include "Editor/ImGui/ImGuiAll.h"
#endif

namespace CoreEngine {

    namespace {
        /// @brief この設定を持つコンポーネントの型名
        constexpr const char* kComponentTypeName = "RayTracedReflection";
        constexpr const char* kCVarPrefix = "r.RTReflection";

#ifdef CORE_EDITOR
        ICVar* FindCVar(const char* name)
        {
            return CVarRegistry::Get().Find(name);
        }
#endif
    }

    void RTReflectionEditor::Initialize(EngineSystem& engine)
    {
        engine_ = &engine;
#ifdef CORE_EDITOR
        // シーンに置かれたコンポーネントのインスペクタとして中身を描く
        inspector_ = Editor::ComponentInspectors::Register(kComponentTypeName, {
            .displayName = "レイトレーシング反射",
            .drawBody = [this](IComponent&) { DrawContent(); return false; },
            });
#endif
    }

    void RTReflectionEditor::DrawContent()
    {
#ifdef CORE_EDITOR
        ImGui::PushID("RayTracedReflection");

        // レイトレーシングが使えないと、入れても空の映り込みのまま
        const RTReflection* reflection = FindEffect();
        const bool usable = reflection && reflection->IsInitialized();
        if (!usable) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f),
                "レイトレーシングが使えないため、物は映りません（空の映り込みだけになります）");
            ImGui::PopTextWrapPos();
            UI::Separator();
        }

        CVar<bool>& enabledCVar = RTReflection::EnabledCVar();
        bool enabled = enabledCVar.Get();
        if (ImGui::Checkbox("物を映す", &enabled)) {
            enabledCVar.Set(enabled);
        }
        if (usable && enabled) {
            const RayTracingDispatchInfo& info = reflection->GetDispatchInfo();
            if (info.status == RayTracingDispatchStatus::Dispatched) {
                ImGui::TextDisabled("このフレームに撃ったレイ %.0f 万本", static_cast<double>(info.rayCount) * 1.0e-4);
            }
        }
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("ガラスは、マテリアルの「まわりの物を映す」も入れると映ります");
        ImGui::PopTextWrapPos();

        UI::Separator();
        CVarUI::DrawRow(FindCVar("r.RTReflection.Intensity"), "強さ", "%.2f");
        CVarUI::DrawRow(FindCVar("r.RTReflection.MaxRoughness"), "映す粗さの上限", "%.2f");
        CVarUI::DrawRow(FindCVar("r.RTReflection.MaxDistance"), "映る距離", "%.0f m");
        CVarUI::DrawRow(FindCVar("r.RTReflection.LocalLights"), "映った物をランプで照らす");
        CVarUI::DrawRow(FindCVar("r.RTReflection.HalfRateRoughness"), "撃つ数を減らす粗さ", "%.2f");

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

    const RTReflection* RTReflectionEditor::FindEffect() const
    {
        RenderDomainContext* domain = engine_ ? engine_->GetRenderDomainContext() : nullptr;
        return domain ? domain->GetRTEffects().Find<RTReflection>() : nullptr;
    }
}
