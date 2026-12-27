#include "pch.h"
#include "ClothBodyInspector.h"

#ifdef CORE_EDITOR

#include "Editor/ImGui/ImGuiAll.h"
#include "Graphics/Cloth/ClothBodyComponent.h"
#include "Graphics/Line/LineManager.h"

#include <algorithm>
#include <string>

namespace CoreEngine
{
namespace ClothBodyInspector
{
    namespace
    {
        const Vector3 kColor{ 0.35f, 0.85f, 1.0f };
        const Vector3 kHoveredColor{ 1.0f, 0.75f, 0.2f };
        constexpr int kLineSegments = 12;

        void ShowCapsule(const Geometry::Capsule& capsule, bool isHovered)
        {
            for (const Line& line : LineManager::GenerateCapsuleLines(capsule.start, capsule.end, capsule.radius,
                     isHovered ? kHoveredColor : kColor, isHovered ? 1.0f : 0.6f, kLineSegments)) {
                LineManager::GetInstance().DrawLine(line.start, line.end, line.color, line.alpha, false);
            }
        }

        bool DrawJointChoice(std::string& joint, const std::vector<std::string>& joints)
        {
            bool changed = false;
            if (ImGui::BeginCombo("骨", joint.empty() ? "（なし）" : joint.c_str())) {
                for (const std::string& name : joints) {
                    if (ImGui::Selectable(name.c_str(), name == joint) && name != joint) {
                        joint = name;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            return changed;
        }

        /// @brief カプセル 1 つぶんの編集 UI
        /// @param removeRequested 削除のボタンを押したら true にする
        /// @param isHovered カーソルが乗っていれば true にする
        bool DrawOne(ClothBodyCapsule& capsule, const std::vector<std::string>& joints, bool& removeRequested, bool& isHovered)
        {
            bool changed = false;
            const bool isOpen = ImGui::TreeNodeEx("##capsule", ImGuiTreeNodeFlags_None, "%s",
                capsule.joint.empty() ? "（骨が未設定）" : capsule.joint.c_str());
            isHovered = ImGui::IsItemHovered();
            if (isOpen) {
                ImGui::BeginGroup();
                changed |= DrawJointChoice(capsule.joint, joints);
                changed |= UI::DragVec3("端 1", capsule.start, 0.002f);
                changed |= UI::DragVec3("端 2", capsule.end, 0.002f);
                changed |= UI::DragFloat("半径", capsule.radius, 0.001f, 0.0f, 100.0f);
                removeRequested = ImGui::SmallButton("このカプセルを削除");
                ImGui::EndGroup();
                isHovered = isHovered || ImGui::IsItemHovered() || ImGui::IsItemActive();
                ImGui::TreePop();
            }
            return changed;
        }
    }

    bool Draw(ClothBodyComponent& body)
    {
        bool changed = false;
        std::vector<ClothBodyCapsule>& capsules = body.GetCapsules();
        const std::vector<std::string> joints = body.ListJointNames();

        UI::SectionHeader("カプセル");
        ImGui::PushTextWrapPos(0.0f);
        if (joints.empty()) {
            UI::Hint("骨で動くモデルが無いので、カプセルを付ける骨がありません");
        } else if (capsules.empty()) {
            UI::Hint("モデルの形から自動で作ったカプセル（水色の線）を使います。下のボタンで一覧に取り出すと、手で直せます。");
        }
        ImGui::PopTextWrapPos();

        ImGui::BeginDisabled(joints.empty());
        if (ImGui::Button("モデルの形から自動で作る")) {
            changed |= body.FitToModel();
        }
        ImGui::SetItemTooltip("今の一覧は捨てて、骨ごとに 1 つずつ作り直す。同じオブジェクトの「布」の材質は含めない");
        ImGui::EndDisabled();

        int removeIndex = -1;
        int hoveredIndex = -1;
        for (int index = 0; index < static_cast<int>(capsules.size()); ++index) {
            bool removeRequested = false;
            bool isHovered = false;
            ImGui::PushID(index);
            changed |= DrawOne(capsules[static_cast<size_t>(index)], joints, removeRequested, isHovered);
            ImGui::PopID();
            if (removeRequested) {
                removeIndex = index;
            }
            if (isHovered) {
                hoveredIndex = index;
            }
        }
        if (removeIndex >= 0) {
            capsules.erase(capsules.begin() + removeIndex);
            hoveredIndex = -1;
            changed = true;
        }

        ImGui::BeginDisabled(joints.empty() || capsules.size() >= ClothBodyComponent::kMaxCapsules);
        if (ImGui::Button("カプセルを追加")) {
            capsules.push_back({ .joint = joints.front() });
            changed = true;
        }
        ImGui::EndDisabled();

        // 骨の見つからない物は出ないので、数が合うときだけ、カーソルの乗ったカプセルを目立たせる
        const ClothBodyInput input = body.BuildFrameInput();
        const bool isMatched = input.capsules.size() == capsules.size();
        for (size_t i = 0; i < input.capsules.size(); ++i) {
            ShowCapsule(input.capsules[i], isMatched && static_cast<int>(i) == hoveredIndex);
        }
        return changed;
    }
}
}

#endif // CORE_EDITOR
