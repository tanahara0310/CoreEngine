#include "pch.h"
#ifdef CORE_EDITOR
#include "ScatterInspector.h"

#include "Editor/ImGui/ImGuiAll.h"
#include "Editor/ImGui/Widgets/DragDropPayload.h"
#include "Editor/ImGui/Widgets/EditorBars.h"
#include "Editor/Inspector/ComponentJsonUndo.h"
#include "Editor/Inspector/InspectorLayout.h"
#include "Editor/Inspector/InspectorRenderer.h"
#include "Graphics/Asset/AssetRef.h"
#include "Graphics/Scatter/ScatterComponent.h"

#include <format>
#include <string>
#include <utility>

namespace CoreEngine::Editor::ScatterInspector
{
    namespace
    {
        constexpr const char* kAddTypeLabel = "種類を足す";
        constexpr const char* kAddModelLabel = "モデルを足す";
        constexpr const char* kRegenerateLabel = "置き直す";

        using InspectorLayout::DragFloatRow;
        using InspectorLayout::DragIntRow;
        using InspectorLayout::LabelRow;

        /// @brief 種類のモデルの一覧（パスの欄に Project のモデルを落とせる）
        bool DrawModels(ScatterType& type)
        {
            bool changed = false;
            int removeAt = -1;
            for (int i = 0; i < static_cast<int>(type.models.size()); ++i) {
                ImGui::PushID(i);
                LabelRow(i == 0 ? "モデル" : "", "置くモデル（Project のモデルを落としてもよい）。複数なら同じ割合で選ぶ");
                const float removeWidth = ImGui::CalcTextSize("消す").x + ImGui::GetStyle().FramePadding.x * 2.0f;
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - removeWidth - ImGui::GetStyle().ItemSpacing.x);
                std::string path = type.models[static_cast<size_t>(i)];
                if (UI::InputStringWithHint("##path", "Application/Assets/…gltf", path, ImGuiInputTextFlags_EnterReturnsTrue)) {
                    type.models[static_cast<size_t>(i)] = path;
                    changed = true;
                }
                if (ImGui::BeginDragDropTarget()) {
                    if (const auto fileName = UI::AcceptPayload<std::string>("MODEL_FILE")) {
                        if (const AssetInfo* const dropped = FindAssetInfo(*fileName, AssetType::Model)) {
                            type.models[static_cast<size_t>(i)] = ToAssetPath(*dropped);
                            changed = true;
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("消す")) {
                    removeAt = i;
                }
                ImGui::PopID();
            }
            if (removeAt >= 0) {
                type.models.erase(type.models.begin() + removeAt);
                changed = true;
            }
            if (type.models.size() < ScatterType::kMaxModels) {
                InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kAddModelLabel));
                if (UI::Bar::Button(kAddModelLabel, false, "モデルの欄を 1 つ足す")) {
                    type.models.emplace_back();
                    changed = true;
                }
            }
            return changed;
        }

        bool DrawTypeBody(ScatterType& type)
        {
            bool changed = false;
            ImGui::PushID("name");
            LabelRow("名前");
            changed |= UI::InputStringWithHint("##value", "岩・木など", type.name);
            ImGui::PopID();
            changed |= DrawModels(type);
            changed |= DragFloatRow("密度", type.density, 0.05f, 0.0f, 100.0f / (type.spacing * type.spacing), "%.2f 個 / 100m²",
                "100m² あたりの数。間隔の格子に 1 つずつより多くは置けない");
            changed |= DragFloatRow("間隔", type.spacing, 0.05f, 0.1f, 1000.0f, "%.2f m",
                "置く格子の間隔。個体どうしはおおむねこれより離れる");
            changed |= DragFloatRow("大きさの下限", type.scaleMin, 0.01f, 0.01f, 100.0f, "%.2f");
            changed |= DragFloatRow("大きさの上限", type.scaleMax, 0.01f, 0.01f, 100.0f, "%.2f");
            int32_t seed = static_cast<int32_t>(type.seed);
            if (DragIntRow("乱数の種", seed, 1.0f, 0, 1'000'000, "変えると置く場所・向き・大きさが変わる")) {
                type.seed = static_cast<uint32_t>(seed);
                changed = true;
            }
            return changed;
        }

        bool DrawTypes(ScatterComponent& scatter)
        {
            std::vector<ScatterType>& types = scatter.EditTypes();
            bool changed = false;
            int removeAt = -1;
            int moveUp = -1;
            int moveDown = -1;
            const float buttonsWidth = ImGui::CalcTextSize("上下消す").x + ImGui::GetStyle().FramePadding.x * 6.0f
                + ImGui::GetStyle().ItemSpacing.x * 2.0f;
            for (int i = 0; i < static_cast<int>(types.size()); ++i) {
                ScatterType& type = types[static_cast<size_t>(i)];
                ImGui::PushID(i);
                changed |= ImGui::Checkbox("##enabled", &type.enabled);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("外すと、この種類を置かない");
                }
                ImGui::SameLine();
                const bool open = ImGui::TreeNodeEx("##type", ImGuiTreeNodeFlags_AllowOverlap | ImGuiTreeNodeFlags_DefaultOpen,
                    "%d. %s", i + 1, type.name.empty() ? "（名前なし）" : type.name.c_str());
                ImGui::SameLine();
                InspectorLayout::AlignToRight(buttonsWidth);
                ImGui::BeginDisabled(i == 0);
                if (ImGui::SmallButton("上")) {
                    moveUp = i;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(i == static_cast<int>(types.size()) - 1);
                if (ImGui::SmallButton("下")) {
                    moveDown = i;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::SmallButton("消す")) {
                    removeAt = i;
                }
                if (open) {
                    changed |= DrawTypeBody(type);
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }

            if (moveUp > 0) {
                std::swap(types[static_cast<size_t>(moveUp)], types[static_cast<size_t>(moveUp) - 1]);
                changed = true;
            } else if (moveDown >= 0) {
                std::swap(types[static_cast<size_t>(moveDown)], types[static_cast<size_t>(moveDown) + 1]);
                changed = true;
            } else if (removeAt >= 0) {
                types.erase(types.begin() + removeAt);
                changed = true;
            }

            if (types.size() < ScatterComponent::kMaxTypes) {
                InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kAddTypeLabel));
                if (UI::Bar::Button(kAddTypeLabel, false, "種類を 1 つ足す")) {
                    ScatterType type;
                    type.name = std::format("種類 {}", types.size() + 1);
                    type.seed = static_cast<uint32_t>(types.size() + 1);
                    types.push_back(std::move(type));
                    changed = true;
                }
            }

            // 欄を動かしている間は置き直さず、手を離してから置き直す
            static bool pendingEdit = false;
            if (changed || (pendingEdit && !ImGui::IsAnyItemActive())) {
                if (ImGui::IsAnyItemActive()) {
                    pendingEdit = true;
                } else {
                    pendingEdit = false;
                    scatter.OnTypesEdited();
                }
            }
            return changed;
        }
    }

    bool Draw(ScatterComponent& scatter, const InspectorRenderer::DrawContext& context)
    {
        const Reflection::TypeDescriptor* const type = scatter.GetTypeDescriptor();
        void* const instance = scatter.GetReflectionInstance();
        if (!type || !instance) {
            return false;
        }

        bool changed = InspectorRenderer::DrawProperties(*type, instance, context, { "areaSize", "instanceCount" });
        if (InspectorLayout::Foldout("種類", true)) {
            changed = ComponentInspectors::DrawWithJsonUndo<ScatterComponent>(scatter,
                [](const ScatterComponent& target, json& state) { target.SaveTypesToJson(state); },
                [](ScatterComponent& target, const json& state) { target.LoadTypesFromJson(state); },
                [](ScatterComponent& target) { return DrawTypes(target); }) || changed;
        }
        if (scatter.GetMissingModelCount() > 0) {
            InspectorLayout::HelpBox(std::format("読めないモデルが {} 個ある（その分は置かない）", scatter.GetMissingModelCount()).c_str(),
                InspectorLayout::Message::Warning);
        }
        InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kRegenerateLabel));
        if (UI::Bar::Button(kRegenerateLabel, false, "今の設定で範囲に置き直す")) {
            scatter.Regenerate();
        }
        return changed;
    }
}

#endif
