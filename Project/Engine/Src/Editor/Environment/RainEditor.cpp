#include "pch.h"
#include "RainEditor.h"

#include "Editor/Inspector/ComponentInspectors.h"
#include "Graphics/Rain/RainCVars.h"
#include "Graphics/RayTracing/Reflection/RTReflection.h"

#ifdef CORE_EDITOR
#include "Editor/ImGui/CVarPanel.h"
#include "Editor/ImGui/ImGuiAll.h"
#endif

namespace CoreEngine {

    namespace {
        /// @brief この設定を持つコンポーネントの型名
        constexpr const char* kComponentTypeName = "RainWeather";
        constexpr const char* kCVarPrefix = "r.Rain";
    }

    void RainEditor::Initialize()
    {
#ifdef CORE_EDITOR
        // シーンに置かれたコンポーネントのインスペクタとして中身を描く
        inspector_ = Editor::ComponentInspectors::Register(kComponentTypeName, {
            .displayName = "雨",
            .drawBody = [this](IComponent&) { DrawContent(); return false; },
            });
#endif
    }

    void RainEditor::DrawContent()
    {
#ifdef CORE_EDITOR
        ImGui::PushID(kComponentTypeName);

        bool enabled = RainCVars::Enabled.Get();
        if (ImGui::Checkbox("雨を使う", &enabled)) {
            RainCVars::Enabled.Set(enabled);
        }
        if (enabled && !RTReflection::IsEnabledByCVar()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f),
                "「レイトレーシング反射」が切れています。濡れた面には空だけが映ります");
            ImGui::PopTextWrapPos();
        }

        UI::Separator();
        CVarUI::DrawRow(&RainCVars::Amount, "雨の強さ", "%.2f");
        CVarUI::DrawRow(&RainCVars::InitialWetness, "始めの濡れ", "%.2f");
        CVarUI::DrawRow(&RainCVars::InitialPuddles, "始めの水たまり", "%.2f");
        CVarUI::DrawRow(&RainCVars::PuddleAmount, "水たまりの量", "%.2f");
        CVarUI::DrawRow(&RainCVars::PuddleSize, "水たまりの大きさ", "%.1f m");
        CVarUI::DrawRow(&RainCVars::PuddleRoughness, "水たまりの粗さ", "%.2f");
        CVarUI::DrawRow(&RainCVars::WetRoughness, "濡れた面の粗さ", "%.2f");
        CVarUI::DrawRow(&RainCVars::WetAlbedoScale, "濡れた面の色の倍率", "%.2f");
        CVarUI::DrawRow(&RainCVars::TimeScale, "時間の進み方", "%.1f 倍");
        CVarUI::DrawRow(&RainCVars::TiltDegrees, "雨の傾き", "%.0f 度");

        CVarUI::DrawRow(&RainCVars::MaxDrops, "雨粒の数");
        CVarUI::DrawRow(&RainCVars::MaxSplashes, "水はねの数");

        int debugView = RainCVars::DebugView.Get();
        if (ImGui::Combo("確かめの表示", &debugView, "なし\0雨が当たる所\0水たまり\0地面の形\0")) {
            RainCVars::DebugView.Set(debugView);
        }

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
}
