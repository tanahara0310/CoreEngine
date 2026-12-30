#include "pch.h"
#include "Editor/Inspector/InspectorRenderer.h"

#ifdef CORE_EDITOR

#include "Editor/Command/EditorCommand.h"
#include "Editor/Command/EditorCommandStack.h"
#include "Editor/ImGui/EditorTheme.h"
#include "Editor/ImGui/ImGuiAll.h"
#include "Editor/ImGui/Widgets/DragDropPayload.h"
#include "Editor/Inspector/InspectorLayout.h"
#include "GameObject/Component/Core/ObjectRef.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Graphics/Asset/AssetRef.h"
#include "Reflection/PropertySerializer.h"
#include "Reflection/PropertyValue.h"
#include "Reflection/TypeDescriptor.h"
#include "Scene/PrefabSystem.h"
#include "Utility/String/ContainsIgnoreCase.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <memory>
#include <numbers>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace CoreEngine
{
    namespace
    {
        namespace Theme = Editor::Theme;

        /// 1 つのプロパティの右クリックのメニュー
        constexpr const char* kPropertyMenuId = "##propertyMenu";

        /// @brief 記述子経由で編集した 1 プロパティを元に戻すコマンド
        /// @details 文脈がコンポーネントを引き直す関数を持っていれば、適用のたびに引き直し、
        ///          プロパティは名前で探す。持っていなければ積んだときの実体へ書く。
        class PropertyEditCommand final : public Editor::IEditorCommand
        {
        public:
            PropertyEditCommand(std::string label, const InspectorRenderer::DrawContext& context, void* instance,
                                const Reflection::PropertyDescriptor& property, Reflection::PropertyValue before)
                : label_(std::move(label)), owner_(context.owner), instance_(instance), property_(&property),
                  propertyName_(property.name), propertyType_(property.type), before_(std::move(before)),
                  onChanged_(context.onChanged), resolveComponent_(context.resolveComponent) {}

            void Undo() override
            {
                const std::optional<Target> target = ResolveTarget();
                if (!target) {
                    return;
                }
                // 積んだ時点では編集後の値が確定していないので、最初の Undo で控える
                if (!hasAfter_) {
                    after_.LoadFrom(*target->property, target->instance);
                    hasAfter_ = after_.IsValid();
                }
                Apply(*target, before_);
            }

            void Redo() override
            {
                const std::optional<Target> target = ResolveTarget();
                if (target && hasAfter_) {
                    Apply(*target, after_);
                }
            }

            std::string GetLabel() const override { return label_; }

            bool References(const void* target) const override
            {
                return !resolveComponent_ && target != nullptr && (target == owner_ || target == instance_);
            }

            bool SurvivesSceneReload() const override { return static_cast<bool>(resolveComponent_); }

        private:
            /// @brief 書き込む先
            struct Target
            {
                void* instance = nullptr;
                const Reflection::PropertyDescriptor* property = nullptr;
                IComponent* component = nullptr; ///< 引き直したコンポーネント（引き直さないなら nullptr）
            };

            std::optional<Target> ResolveTarget() const
            {
                if (!resolveComponent_) {
                    if (!instance_ || !property_) {
                        return std::nullopt;
                    }
                    return Target{ instance_, property_, nullptr };
                }

                IComponent* const component = resolveComponent_();
                const Reflection::TypeDescriptor* const type = component ? component->GetTypeDescriptor() : nullptr;
                const Reflection::PropertyDescriptor* const property =
                    type ? type->Find(propertyName_.c_str()) : nullptr;
                void* const instance = component ? component->GetReflectionInstance() : nullptr;
                if (!property || property->type != propertyType_ || !instance) {
                    return std::nullopt;
                }
                return Target{ instance, property, component };
            }

            void Apply(const Target& target, const Reflection::PropertyValue& value)
            {
                if (!value.StoreTo(*target.property, target.instance)) {
                    return;
                }
                if (target.component) {
                    target.component->OnPropertyChanged(*target.property);
                } else if (onChanged_) {
                    onChanged_(*target.property);
                }
            }

            std::string label_;
            const void* owner_ = nullptr;
            void*       instance_ = nullptr;
            const Reflection::PropertyDescriptor* property_ = nullptr;
            std::string propertyName_;
            Reflection::PropertyType propertyType_{};
            Reflection::PropertyValue before_;
            Reflection::PropertyValue after_;
            bool hasAfter_ = false;
            std::function<void(const Reflection::PropertyDescriptor&)> onChanged_;
            std::function<IComponent*()> resolveComponent_;
        };

        /// @brief 範囲指定からドラッグ速度を決める
        float ResolveSpeed(const Reflection::PropertyRange& range, float fallback)
        {
            if (range.speed > 0.0f) {
                return range.speed;
            }
            if (range.valid && range.max > range.min) {
                return (range.max - range.min) / 400.0f;
            }
            return fallback;
        }

        /// @brief 表示用の倍率を掛けた値で欄を描き、動いた成分だけを書き戻す
        /// @param drawField 倍率を掛けた値の配列を受け取って欄を描き、動いたら true を返す関数
        template <class DrawField>
        bool DrawScaled(float* values, int count, float scale, DrawField&& drawField)
        {
            constexpr int kMaxComponents = 4;
            float shown[kMaxComponents]{};
            for (int i = 0; i < count; ++i) {
                shown[i] = values[i] * scale;
            }
            if (!drawField(shown)) {
                return false;
            }
            for (int i = 0; i < count; ++i) {
                if (shown[i] != values[i] * scale) {
                    values[i] = shown[i] / scale;
                }
            }
            return true;
        }

        /// @brief 表示用の倍率を掛けてベクトルの欄を描く（範囲と速度にも同じ倍率を掛ける）
        bool DragScaledVector(const char* id, float* values, int count, const Reflection::PropertyRange& r, float scale)
        {
            const float min = r.valid ? r.min * scale : 0.0f;
            const float max = r.valid ? r.max * scale : 0.0f;
            return DrawScaled(values, count, scale, [&](float* shown) {
                return InspectorLayout::VectorField(id, shown, count, ResolveSpeed(r, 0.01f) * scale, min, max);
                });
        }

        /// @brief XZ の向きを、+X から +Z へ回した角度（度）でドラッグして書き換える（書き込む値は長さ 1）
        bool DragDirection(const char* id, Vector2& direction)
        {
            constexpr float kRadToDeg = 180.0f / std::numbers::pi_v<float>;
            float degrees = std::atan2(direction.y, direction.x) * kRadToDeg;
            if (degrees < 0.0f) {
                degrees += 360.0f;
            }
            if (!ImGui::DragFloat(id, &degrees, 0.5f, 0.0f, 0.0f, "%.0f°")) {
                return false;
            }
            degrees = std::fmod(degrees, 360.0f);
            if (degrees < 0.0f) {
                degrees += 360.0f;
            }
            const float radians = degrees / kRadToDeg;
            direction = Vector2{ std::cos(radians), std::sin(radians) };
            return true;
        }

        /// @brief 文字列を候補の一覧から選ぶ欄（一覧の上の入力欄に名前を打って Enter でも決まる）
        /// @param instance 候補を記述子に尋ねるときに渡す持ち主
        /// @return 別の値を選んだら true
        bool DrawStringChoices(const Reflection::PropertyDescriptor& p, std::string& value, const void* instance)
        {
            if (!ImGui::BeginCombo("##value", value.empty() ? "（なし）" : value.c_str())) {
                return false;
            }

            bool changed = false;
            static std::string typed;
            if (ImGui::IsWindowAppearing()) {
                typed = value;
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (UI::InputStringWithHint("##typed", "名前を入力して Enter", typed, ImGuiInputTextFlags_EnterReturnsTrue)) {
                if (!typed.empty() && typed != value) {
                    value = typed;
                    changed = true;
                }
                ImGui::CloseCurrentPopup();
            }
            ImGui::Separator();

            for (const std::string& choice : p.stringChoices(instance)) {
                const bool selected = choice == value;
                if (ImGui::Selectable(choice.c_str(), selected) && !selected) {
                    value = choice;
                    changed = true;
                }
                if (selected) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
            return changed;
        }

        /// @brief 値を表示用の文字列にする（編集できない欄に使う）
        std::string FormatValue(const Reflection::PropertyDescriptor& p, const void* value)
        {
            using Reflection::PropertyType;
            const float s = p.displayScale;
            switch (p.type) {
            case PropertyType::Bool:
                return *static_cast<const bool*>(value) ? "true" : "false";
            case PropertyType::Int: {
                const int number = *static_cast<const int*>(value);
                if (p.enumNames && number >= 0 && number < p.enumCount) {
                    return p.enumNames[number];
                }
                return std::to_string(number);
            }
            case PropertyType::Float:
                return std::format("{:.3f}", *static_cast<const float*>(value) * s);
            case PropertyType::Vector2: {
                const auto& v = *static_cast<const Vector2*>(value);
                return std::format("{:.3f}, {:.3f}", v.x * s, v.y * s);
            }
            case PropertyType::Vector3: {
                const auto& v = *static_cast<const Vector3*>(value);
                return std::format("{:.3f}, {:.3f}, {:.3f}", v.x * s, v.y * s, v.z * s);
            }
            case PropertyType::Vector4:
            case PropertyType::Color: {
                const auto& v = *static_cast<const Vector4*>(value);
                return std::format("{:.3f}, {:.3f}, {:.3f}, {:.3f}", v.x, v.y, v.z, v.w);
            }
            case PropertyType::String:
                return *static_cast<const std::string*>(value);
            case PropertyType::ObjectRef: {
                const auto& ref = *static_cast<const Reflection::ObjectRefValue*>(value);
                return ref.objectId.IsValid() ? "◆ #" + ref.objectId.ToString() : std::string("（なし）");
            }
            case PropertyType::AssetRef: {
                const auto& ref = *static_cast<const Reflection::AssetRefValue*>(value);
                return ref.path.empty() ? std::string("（なし）") : ref.path;
            }
            case PropertyType::Array:
                return std::format("{} 個", static_cast<const Reflection::ArrayValue*>(value)->elements.size());
            }
            return {};
        }

        /// @brief 編集できないプロパティを、沈んだ欄に淡い文字で描く
        /// @return 行にカーソルが乗っていれば true
        bool DrawReadOnly(const Reflection::PropertyDescriptor& p, const void* value)
        {
            bool hovered = InspectorLayout::BeginRow(p.displayName, Theme::kTextDim);

            const ImVec2 min = ImGui::GetCursorScreenPos();
            const ImVec2 size((std::max)(1.0f, ImGui::CalcItemWidth()), ImGui::GetFrameHeight());
            const ImVec2 max(min.x + size.x, min.y + size.y);
            ImDrawList* const drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled(min, max, ImGui::GetColorU32(Theme::kDeepest), ImGui::GetStyle().FrameRounding);

            const std::string text = FormatValue(p, value);
            const ImVec2 padding = ImGui::GetStyle().FramePadding;
            drawList->PushClipRect(min, max, true);
            drawList->AddText(ImVec2(min.x + padding.x, min.y + padding.y),
                ImGui::GetColorU32(Theme::kTextMute), text.c_str());
            drawList->PopClipRect();

            ImGui::Dummy(size);
            hovered = ImGui::IsItemHovered() || hovered;
            return hovered;
        }

        /// @brief 型に応じたウィジェットを 1 つ描く
        /// @param p 範囲・表示の倍率・値の名前・不透明度の扱いを読む記述子
        /// @param type 描く値の型（配列の要素なら `p.elementType`）
        bool DrawValueWidget(const Reflection::PropertyDescriptor& p, Reflection::PropertyType type,
                             const char* label, void* value)
        {
            using Reflection::PropertyType;
            const Reflection::PropertyRange& r = p.range;
            const bool ranged = r.valid && r.max > r.min;
            const float scale = p.displayScale > 0.0f ? p.displayScale : 1.0f;

            switch (type) {
            case PropertyType::Bool:
                return ImGui::Checkbox(label, static_cast<bool*>(value));
            case PropertyType::Int: {
                auto* const number = static_cast<int*>(value);
                if (p.enumNames && p.enumCount > 0) {
                    return InspectorLayout::EnumCombo(label, number, p.enumNames, p.enumCount);
                }
                const int iMin = r.valid ? static_cast<int>(r.min) : 0;
                const int iMax = r.valid ? static_cast<int>(r.max) : 0;
                const auto drawField = [&] {
                    return ImGui::DragInt(label, number, ResolveSpeed(r, 1.0f), iMin, iMax);
                };
                return ranged
                    ? InspectorLayout::FilledField((static_cast<float>(*number) - r.min) / (r.max - r.min), drawField)
                    : drawField();
            }
            case PropertyType::Float: {
                auto* const number = static_cast<float*>(value);
                const float min = r.valid ? r.min * scale : 0.0f;
                const float max = r.valid ? r.max * scale : 0.0f;
                const auto drawField = [&] {
                    return DrawScaled(number, 1, scale, [&](float* shown) {
                        return ImGui::DragFloat(label, shown, ResolveSpeed(r, 0.01f) * scale, min, max);
                        });
                };
                return ranged ? InspectorLayout::FilledField((*number - r.min) / (r.max - r.min), drawField) : drawField();
            }
            case PropertyType::Vector2:
                if (Reflection::HasFlag(p.flags, Reflection::PropertyFlags::Direction)) {
                    return DragDirection(label, *static_cast<Vector2*>(value));
                }
                return DragScaledVector(label, &static_cast<Vector2*>(value)->x, 2, r, scale);
            case PropertyType::Vector3:
                return DragScaledVector(label, &static_cast<Vector3*>(value)->x, 3, r, scale);
            case PropertyType::Vector4:
                return DragScaledVector(label, &static_cast<Vector4*>(value)->x, 4, r, scale);
            case PropertyType::Color:
                return InspectorLayout::ColorSwatch(label, &static_cast<Vector4*>(value)->x,
                    !Reflection::HasFlag(p.flags, Reflection::PropertyFlags::NoAlpha));
            case PropertyType::String: {
                std::string& text = *static_cast<std::string*>(value);
                if (Reflection::HasFlag(p.flags, Reflection::PropertyFlags::Multiline)) {
                    return UI::InputStringMultiline(label, text, ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 4.5f));
                }
                return UI::InputString(label, text);
            }
            case PropertyType::ObjectRef:
            case PropertyType::AssetRef:
            case PropertyType::Array:
                return false;
            }
            return false;
        }

        /// @brief 配列の欄を描く（要素ごとの欄と、消す・並べ替える・足すボタン）
        /// @param instance 候補を記述子に尋ねるときに渡す持ち主
        /// @param labelColor 見出しの文字の色
        /// @param structureChanged 要素を足す・消す・並べ替えたら true にする
        /// @return 要素の値か並びが変わったら true
        bool DrawArray(const Reflection::PropertyDescriptor& p, Reflection::ArrayValue& array, const void* instance,
                       const ImVec4& labelColor, bool& structureChanged)
        {
            std::vector<Reflection::ArrayValue::Element>& elements = array.elements;
            ImGui::PushStyleColor(ImGuiCol_Text, labelColor);
            const bool open = ImGui::TreeNodeEx("##array",
                ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_NoTreePushOnOpen,
                "%s（%d 個）", p.displayName, static_cast<int>(elements.size()));
            ImGui::PopStyleColor();
            // 見出しを右クリックしてもプロパティのメニューを開く（ID をずらさないよう、字下げの前に行う）
            ImGui::OpenPopupOnItemClick(kPropertyMenuId, ImGuiPopupFlags_MouseButtonRight);
            if (!open) {
                return false;
            }
            ImGui::TreePush("##array");

            bool edited = false;
            const size_t count = elements.size();
            size_t removeAt = count;
            size_t swapAt = count;
            for (size_t i = 0; i < elements.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::SmallButton("削除")) {
                    removeAt = i;
                }
                ImGui::SameLine();
                ImGui::BeginDisabled(i == 0);
                if (ImGui::SmallButton("上へ")) {
                    swapAt = i - 1;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(i + 1 == elements.size());
                if (ImGui::SmallButton("下へ")) {
                    swapAt = i;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::Text("%d", static_cast<int>(i));
                if (void* const data = Reflection::ArrayElementData(p.elementType, elements[i])) {
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    const bool isChosen = p.elementType == Reflection::PropertyType::String && p.stringChoices;
                    edited = (isChosen ? DrawStringChoices(p, *static_cast<std::string*>(data), instance)
                                       : DrawValueWidget(p, p.elementType, "##value", data)) || edited;
                }
                ImGui::PopID();
            }
            if (ImGui::SmallButton("要素を追加")) {
                elements.push_back(Reflection::MakeArrayElement(p.elementType));
                structureChanged = true;
            }
            ImGui::TreePop();

            if (removeAt < count) {
                elements.erase(elements.begin() + static_cast<std::ptrdiff_t>(removeAt));
                structureChanged = true;
            } else if (swapAt + 1 < count) {
                std::swap(elements[swapAt], elements[swapAt + 1]);
                structureChanged = true;
            }
            return edited || structureChanged;
        }

        /// @brief ObjectRef の値を、指定したオブジェクトの指せるコンポーネントへ向け直す
        /// @return 繋ぎ先が変わったら true
        bool Retarget(Reflection::ObjectRefValue& ref, const GameObject& object,
                      const Reflection::PropertyDescriptor& p)
        {
            const IComponent* component = FindReferencedComponent(object, p, {});
            if (!component) {
                return false;
            }

            Reflection::ObjectRefValue next{ object.GetObjectId(), component->GetTypeName() };
            if (next == ref) {
                return false;
            }
            ref = std::move(next);
            return true;
        }

        /// @brief コンボの枠の範囲（矢印を除く）を、描く前に控える
        struct ComboPreviewArea
        {
            ImDrawList* drawList = nullptr;
            ImVec2 min;
            ImVec2 max;
        };

        ComboPreviewArea CaptureComboPreviewArea()
        {
            ComboPreviewArea area;
            area.drawList = ImGui::GetWindowDrawList();
            area.min = ImGui::GetCursorScreenPos();
            const float height = ImGui::GetFrameHeight();
            area.max = ImVec2(area.min.x + ImGui::CalcItemWidth() - height, area.min.y + height);
            return area;
        }

        /// @brief ObjectRef の繋ぎ先を選ぶ欄を描く（候補の一覧と Hierarchy からのドロップ）
        /// @return 繋ぎ先が変わったら true
        bool DrawObjectRef(const Reflection::PropertyDescriptor& p, Reflection::ObjectRefValue& ref,
                           const GameObjectManager* objects)
        {
            const GameObject* target =
                (objects && ref.objectId.IsValid()) ? objects->FindObject(ref.objectId) : nullptr;
            const bool missing = ref.objectId.IsValid() &&
                (!target || !FindReferencedComponent(*target, p, ref.componentType));

            std::string name = "（なし）";
            std::string idText;
            const char* icon = nullptr;
            if (missing) {
                name = "（見つかりません " + ref.objectId.ToString() + "）";
            } else if (target) {
                name = target->GetDisplayName();
                idText = "#" + InspectorLayout::ShortId(ref.objectId.ToString(), 4);
                icon = "◆";
            }

            // 中身は枠の上に重ねて描く。開くとポップアップが今の窓になるので、描く先を先に控える
            const ComboPreviewArea area = CaptureComboPreviewArea();
            const bool open = ImGui::BeginCombo("##value", "");
            InspectorLayout::DrawReferencePreview(area.drawList, area.min, area.max,
                icon, name.c_str(), idText.c_str(), missing);

            bool edited = false;
            if (!open) {
                // 閉じた欄へ Hierarchy のオブジェクトを落とすと繋ぎ替える
                if (ImGui::BeginDragDropTarget()) {
                    if (const auto droppedId = UI::AcceptPayload<std::uint64_t>(InspectorRenderer::kObjectDragPayload);
                        droppedId && objects) {
                        if (const GameObject* dropped = objects->FindObject(ObjectId{ *droppedId })) {
                            edited = Retarget(ref, *dropped, p);
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                if (ImGui::IsItemHovered() && ref.objectId.IsValid()) {
                    ImGui::SetTooltip("ID %s\n%s",
                        ref.objectId.ToString().c_str(), ref.componentType.c_str());
                }
                return edited;
            }

            if (ImGui::Selectable("（なし）", !ref.objectId.IsValid()) && ref.objectId.IsValid()) {
                ref = Reflection::ObjectRefValue{};
                edited = true;
            }
            if (objects) {
                for (const auto& object : objects->GetAllObjects()) {
                    if (!object || object->IsMarkedForDestroy() ||
                        !FindReferencedComponent(*object, p, {})) {
                        continue;
                    }

                    const bool selected = object->GetObjectId() == ref.objectId;
                    ImGui::PushID(object.get());
                    if (ImGui::Selectable(object->GetDisplayName(), selected)) {
                        edited = Retarget(ref, *object, p) || edited;
                    }
                    if (selected) {
                        ImGui::SetItemDefaultFocus();
                    }
                    ImGui::PopID();
                }
            }
            ImGui::EndCombo();
            return edited;
        }

        /// @brief ProjectView からドラッグされるファイルのペイロード名（中身はファイル名）
        const char* FileDragPayloadOf(AssetType type)
        {
            switch (type) {
            case AssetType::Texture: return "TEXTURE_FILE";
            case AssetType::Model:   return "MODEL_FILE";
            case AssetType::Audio:   return "AUDIO_FILE";
            case AssetType::Prefab:  return "PREFAB_FILE";
            case AssetType::Material: return "MATERIAL_FILE";
            case AssetType::AnimatorController: return "ANIMATOR_FILE";
            case AssetType::VisualEffect: return "VFX_FILE";
            case AssetType::Decal:   return "DECAL_FILE";
            case AssetType::LightProfile: return "LIGHT_PROFILE_FILE";
            default:                 return nullptr;
            }
        }

        /// @brief AssetRef の値を、指定したアセットへ向け直す
        /// @return 指す先が変わったら true
        bool RetargetAsset(Reflection::AssetRefValue& ref, const AssetInfo& info)
        {
            Reflection::AssetRefValue next{ info.guid, ToAssetPath(info) };
            if (next == ref) {
                return false;
            }
            ref = std::move(next);
            return true;
        }

        /// @brief AssetRef の指す先を選ぶ欄を描く（種類で絞った一覧と ProjectView からのドロップ）
        /// @param instance 何も指していないときの表示を記述子に尋ねるときに渡す持ち主
        /// @return 指す先が変わったら true
        bool DrawAssetRef(const Reflection::PropertyDescriptor& p, Reflection::AssetRefValue& ref,
                          const void* instance)
        {
            const AssetInfo* target = ResolveAssetRef(ref);
            const bool isSet = !ref.guid.empty() || !ref.path.empty();
            const bool invalid = isSet && (!target || target->type != p.assetType);

            std::string name = "（なし）";
            std::string idText;
            const char* icon = nullptr;
            if (!isSet && p.emptyText) {
                if (std::string text = p.emptyText(instance); !text.empty()) {
                    name = std::move(text);
                    icon = InspectorLayout::AssetGlyph(p.assetType);
                }
            } else if (isSet && !target) {
                name = "（見つかりません " + (ref.path.empty() ? ref.guid : ref.path) + "）";
            } else if (invalid) {
                name = "（種類が違います " + target->fileName + "）";
            } else if (target) {
                name = target->fileName;
                idText = InspectorLayout::ShortId(ref.guid);
                icon = InspectorLayout::AssetGlyph(target->type);
            }

            // 中身は枠の上に重ねて描く。開くとポップアップが今の窓になるので、描く先を先に控える
            const ComboPreviewArea area = CaptureComboPreviewArea();
            const bool open = ImGui::BeginCombo("##value", "");
            InspectorLayout::DrawReferencePreview(area.drawList, area.min, area.max,
                icon, name.c_str(), idText.c_str(), invalid);

            bool edited = false;
            if (!open) {
                // 閉じた欄へ ProjectView の同じ種類のファイルを落とすと指し直す
                const char* payloadType = FileDragPayloadOf(p.assetType);
                if (payloadType && ImGui::BeginDragDropTarget()) {
                    if (const auto fileName = UI::AcceptPayload<std::string>(payloadType)) {
                        const AssetInfo* dropped = FindAssetInfo(*fileName);
                        if (dropped && dropped->type == p.assetType) {
                            edited = RetargetAsset(ref, *dropped);
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                if (ImGui::IsItemHovered() && isSet) {
                    ImGui::SetTooltip("%s\nGUID %s", ref.path.c_str(),
                        ref.guid.empty() ? "（なし）" : ref.guid.c_str());
                }
                return edited;
            }

            // 一覧の先頭に絞り込み欄を置き、その種類のアセットだけを並べる
            static char filter[128] = "";
            if (ImGui::IsWindowAppearing()) {
                filter[0] = '\0';
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##filter", "絞り込み", filter, sizeof(filter));

            if (ImGui::Selectable("（なし）", !isSet) && isSet) {
                ref = Reflection::AssetRefValue{};
                edited = true;
            }
            for (const AssetInfo* info : AssetDatabase::GetInstance().GetAssetsOfType(p.assetType)) {
                const std::string path = ToAssetPath(*info);
                if (!ContainsIgnoreCase(path, filter)) {
                    continue;
                }

                const bool selected = info == target;
                ImGui::PushID(info->guid.c_str());
                if (ImGui::Selectable(info->fileName.c_str(), selected)) {
                    edited = RetargetAsset(ref, *info) || edited;
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", path.c_str());
                }
                if (selected) {
                    ImGui::SetItemDefaultFocus();
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
            return edited;
        }

        /// @brief 1 つのプロパティの、既定値とプレハブとの見比べ
        struct PropertyState
        {
            const json* defaultValue = nullptr; ///< 新しく作ったときの値（分からなければ nullptr）
            bool modified = false;              ///< 既定値と違うか
            const json* prefabValue = nullptr;  ///< プレハブでの値（プレハブに無ければ nullptr）
            bool overridden = false;            ///< プレハブと違うか
        };

        /// @brief 今の値を既定値・プレハブの値と見比べる
        PropertyState InspectState(const Reflection::PropertyDescriptor& p, const void* instance,
                                   const InspectorRenderer::DrawContext& context)
        {
            PropertyState state;
            if (!p.IsSaved() || (!context.defaultParameters && !context.prefabParameters)) {
                return state;
            }
            const json current = Reflection::PropertySerializer::PropertyToJson(p, instance);

            if (context.defaultParameters) {
                const auto found = context.defaultParameters->find(p.name);
                if (found != context.defaultParameters->end()) {
                    state.defaultValue = &*found;
                    state.modified = !PrefabSystem::SameValue(*found, current);
                }
            }
            if (context.prefabParameters) {
                const auto found = context.prefabParameters->find(p.name);
                if (found != context.prefabParameters->end()) {
                    state.prefabValue = &*found;
                    state.overridden = !PrefabSystem::SameValue(*found, current);
                } else {
                    state.overridden = true;
                }
            }
            return state;
        }

        /// @brief ラベルの色（既定値から変えていれば橙）
        const ImVec4& LabelColorOf(const PropertyState& state)
        {
            return state.modified ? Theme::kWarm : Theme::kTextDim;
        }

        /// @brief プレハブと違う値の行の左端（窓の余白）に線を引く
        void DrawOverrideMark(const PropertyState& state, const ImVec2& rowStart)
        {
            if (!state.overridden) {
                return;
            }
            ImGui::GetWindowDrawList()->AddRectFilled(
                ImVec2(rowStart.x - 4.0f, rowStart.y), ImVec2(rowStart.x - 1.0f, ImGui::GetItemRectMax().y),
                ImGui::GetColorU32(Theme::kAccent));
        }

        /// @brief 保存形の値をプロパティへ書き込み、元に戻すコマンドを作る
        /// @return 書き込めなければ nullptr
        std::unique_ptr<Editor::IEditorCommand> AssignFromJson(const Reflection::PropertyDescriptor& p,
            void* instance, const json& node, const InspectorRenderer::DrawContext& context, std::string label)
        {
            Reflection::PropertyValue before;
            before.LoadFrom(p, instance);
            if (!Reflection::PropertySerializer::JsonToProperty(p, instance, node)) {
                return nullptr;
            }
            if (context.onChanged) { context.onChanged(p); }
            return std::make_unique<PropertyEditCommand>(std::move(label), context, instance, p, std::move(before));
        }

        /// @brief 値を書き込み、書き込めたら履歴へ積む
        /// @return 書き込めたら true
        bool AssignAndPush(const Reflection::PropertyDescriptor& p, void* instance, const json& node,
                           const InspectorRenderer::DrawContext& context, std::string label)
        {
            std::unique_ptr<Editor::IEditorCommand> command = AssignFromJson(p, instance, node, context, std::move(label));
            if (!command) {
                return false;
            }
            Editor::EditorCommandStack::Get().Push(std::move(command));
            return true;
        }

        /// @brief プロパティの右クリックのメニュー（既定値へ戻す・プレハブの値に戻す・プレハブへ適用）
        /// @return 値を書き換えたら true
        bool DrawPropertyMenu(const Reflection::PropertyDescriptor& p, void* instance, const PropertyState& state,
                              const InspectorRenderer::DrawContext& context, const std::string& ownerLabel)
        {
            if (!ImGui::BeginPopup(kPropertyMenuId)) {
                return false;
            }

            bool changed = false;
            ImGui::TextDisabled("%s", p.displayName);
            ImGui::Separator();

            if (ImGui::MenuItem("既定値へ戻す", nullptr, false, state.modified && state.defaultValue)) {
                changed = AssignAndPush(p, instance, *state.defaultValue, context,
                    ownerLabel + " の " + p.displayName + " を既定値へ戻す");
            }

            if (context.prefabParameters) {
                ImGui::Separator();
                if (ImGui::MenuItem("プレハブの値に戻す", nullptr, false, state.overridden && state.prefabValue)) {
                    changed = AssignAndPush(p, instance, *state.prefabValue, context,
                        ownerLabel + " の " + p.displayName + " をプレハブの値に戻す") || changed;
                }
                const bool canApply = state.overridden && context.applyToPrefab &&
                    p.type != Reflection::PropertyType::ObjectRef;
                if (ImGui::MenuItem("この値をプレハブへ適用", nullptr, false, canApply)) {
                    context.applyToPrefab(p);
                }
            }

            ImGui::EndPopup();
            return changed;
        }

        /// @brief 一覧から選ぶ欄か（ObjectRef / AssetRef / 名前付きの整数 / 候補のある文字列）
        bool IsChosenFromList(const Reflection::PropertyDescriptor& p)
        {
            return p.type == Reflection::PropertyType::ObjectRef
                || p.type == Reflection::PropertyType::AssetRef
                || (p.type == Reflection::PropertyType::Int && p.enumNames != nullptr)
                || (p.type == Reflection::PropertyType::String && p.stringChoices != nullptr);
        }

        /// @brief 直前の項目か行にカーソルが乗っていれば、プロパティの説明を出す
        void ShowPropertyTooltip(const Reflection::PropertyDescriptor& p, bool hovered)
        {
            if (hovered && p.tooltip && p.tooltip[0] != '\0') {
                ImGui::SetTooltip("%s", p.tooltip);
            }
        }

        /// @brief 履歴に出す持ち主の名前
        std::string OwnerLabelOf(const Reflection::TypeDescriptor& type, const InspectorRenderer::DrawContext& context)
        {
            if (!context.label.empty()) {
                return context.label;
            }
            return type.displayName && type.displayName[0] ? type.displayName : type.name;
        }

        /// @brief プロパティを 1 つ、左にラベル・右に欄の行で描く
        /// @return 値が変更されたら true
        bool DrawOne(const Reflection::PropertyDescriptor& p, void* instance,
                     const InspectorRenderer::DrawContext& context, const std::string& ownerLabel)
        {
            bool changed = false;
            if (!p.IsVisible() || !p.IsValid() || (p.visibleWhen && !p.visibleWhen(instance))) {
                return changed;
            }

            // 値を自分で持たない型もあるので、記述子の getter で控えに読み出してから編集する。
            // 編集されたら setter で書き戻す
            Reflection::PropertyValue current;
            current.LoadFrom(p, instance);
            void* value = current.Data(p.type);
            if (!value) {
                return changed;
            }

            ImGui::PushID(p.name.c_str());
            const ImVec2 rowStart = ImGui::GetCursorScreenPos();

            if (!p.IsEditable()) {
                ShowPropertyTooltip(p, DrawReadOnly(p, value));
                ImGui::PopID();
                return changed;
            }

            // 持ち主が止めたプロパティは、欄を出すだけで値を書き戻さない
            if (context.isLocked && context.isLocked(p)) {
                const bool labelHovered = InspectorLayout::BeginRow(p.displayName, Theme::kTextDim);
                ImGui::BeginDisabled();
                if (p.type == Reflection::PropertyType::ObjectRef) {
                    DrawObjectRef(p, *static_cast<Reflection::ObjectRefValue*>(value), context.objects);
                } else {
                    DrawValueWidget(p, p.type, "##value", value);
                }
                ImGui::EndDisabled();
                const bool hovered = labelHovered || ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
                if (hovered && !context.lockedReason.empty()) {
                    ImGui::SetTooltip("%s", context.lockedReason.c_str());
                }
                ImGui::PopID();
                return changed;
            }

            const PropertyState state = InspectState(p, instance, context);

            // 一覧から選ぶ欄（ObjectRef / AssetRef / 名前付きの整数）は選んだその場で履歴へ積む
            if (IsChosenFromList(p)) {
                Reflection::PropertyValue before;
                before.CopyFrom(p.type, value);

                const bool labelHovered = InspectorLayout::BeginRow(p.displayName, LabelColorOf(state), kPropertyMenuId);
                bool retargeted = false;
                switch (p.type) {
                case Reflection::PropertyType::ObjectRef:
                    retargeted = DrawObjectRef(p, *static_cast<Reflection::ObjectRefValue*>(value), context.objects);
                    break;
                case Reflection::PropertyType::AssetRef:
                    retargeted = DrawAssetRef(p, *static_cast<Reflection::AssetRefValue*>(value), instance);
                    break;
                case Reflection::PropertyType::String:
                    retargeted = DrawStringChoices(p, *static_cast<std::string*>(value), instance);
                    break;
                default:
                    retargeted = DrawValueWidget(p, p.type, "##value", value);
                    break;
                }
                const bool hovered = ImGui::IsItemHovered() || labelHovered;
                ImGui::OpenPopupOnItemClick(kPropertyMenuId, ImGuiPopupFlags_MouseButtonRight);
                DrawOverrideMark(state, rowStart);

                if (retargeted) {
                    current.StoreTo(p, instance);
                    changed = true;
                    if (context.onChanged) { context.onChanged(p); }
                    Editor::EditorCommandStack::Get().Push(std::make_unique<PropertyEditCommand>(
                        ownerLabel + " の " + p.displayName, context, instance, p, std::move(before)));
                }
                changed = DrawPropertyMenu(p, instance, state, context, ownerLabel) || changed;
                ImGui::PopID();
                ShowPropertyTooltip(p, hovered);
                return changed;
            }

            // 配列は要素の欄とボタンを 1 つの項目にまとめる。並びの変更はその場で、値の編集は離したときに履歴へ積む
            if (p.type == Reflection::PropertyType::Array) {
                static Reflection::PropertyValue arraySnapshot;
                Reflection::PropertyValue before;
                before.CopyFrom(p.type, value);

                ImGui::BeginGroup();
                bool structureChanged = false;
                const bool edited = DrawArray(p, *static_cast<Reflection::ArrayValue*>(value), instance,
                    LabelColorOf(state), structureChanged);
                ImGui::EndGroup();
                const bool hovered = ImGui::IsItemHovered();

                if (edited) {
                    current.StoreTo(p, instance);
                    changed = true;
                    if (context.onChanged) { context.onChanged(p); }
                }
                if (ImGui::IsItemDeactivatedAfterEdit() && arraySnapshot.IsValid()) {
                    if (!arraySnapshot.Equals(p.type, before.Data(p.type))) {
                        Editor::EditorCommandStack::Get().Push(std::make_unique<PropertyEditCommand>(
                            ownerLabel + " の " + p.displayName, context, instance, p, arraySnapshot));
                    }
                    arraySnapshot.Reset();
                }
                if (ImGui::IsItemActivated()) {
                    arraySnapshot = before;
                }
                if (structureChanged) {
                    Editor::EditorCommandStack::Get().Push(std::make_unique<PropertyEditCommand>(
                        ownerLabel + " の " + p.displayName, context, instance, p, std::move(before)));
                    arraySnapshot.Reset();
                }
                DrawOverrideMark(state, rowStart);
                changed = DrawPropertyMenu(p, instance, state, context, ownerLabel) || changed;
                ImGui::PopID();
                ShowPropertyTooltip(p, hovered);
                return changed;
            }

            // 描く前の値を控え、掴んだフレームでそれを編集前の値として持ち、離した瞬間に 1 件だけ履歴へ積む。
            // ImGui のアクティブ項目は同時に 1 つなので控えも 1 つでよい
            static Reflection::PropertyValue editSnapshot;
            Reflection::PropertyValue before;
            before.CopyFrom(p.type, value);

            const bool labelHovered = InspectorLayout::BeginRow(p.displayName, LabelColorOf(state), kPropertyMenuId);
            const bool edited = DrawValueWidget(p, p.type, "##value", value);
            const bool hovered = ImGui::IsItemHovered() || labelHovered;
            if (ImGui::IsItemActivated()) {
                editSnapshot = std::move(before);
            }
            if (edited) {
                current.StoreTo(p, instance);
                changed = true;
                if (context.onChanged) { context.onChanged(p); }
            }
            if (ImGui::IsItemDeactivatedAfterEdit() && editSnapshot.IsValid()) {
                // 掴んだだけで値が変わっていないなら履歴を汚さない
                if (!editSnapshot.Equals(p.type, value)) {
                    Editor::EditorCommandStack::Get().Push(std::make_unique<PropertyEditCommand>(
                        ownerLabel + " の " + p.displayName, context, instance, p, editSnapshot));
                }
                editSnapshot.Reset();
            }
            ImGui::OpenPopupOnItemClick(kPropertyMenuId, ImGuiPopupFlags_MouseButtonRight);
            DrawOverrideMark(state, rowStart);
            changed = DrawPropertyMenu(p, instance, state, context, ownerLabel) || changed;
            ImGui::PopID();
            ShowPropertyTooltip(p, hovered);
            return changed;
        }
    }

    bool InspectorRenderer::Draw(const Reflection::TypeDescriptor& type, void* instance,
                                 const DrawContext& context)
    {
        if (!instance) {
            return false;
        }

        const std::string ownerLabel = OwnerLabelOf(type, context);
        bool changed = false;
        for (const auto& p : type.properties) {
            changed = DrawOne(p, instance, context, ownerLabel) || changed;
        }
        return changed;
    }

    bool InspectorRenderer::DrawProperties(const Reflection::TypeDescriptor& type, void* instance,
                                           const DrawContext& context, std::initializer_list<const char*> names)
    {
        if (!instance) {
            return false;
        }

        const std::string ownerLabel = OwnerLabelOf(type, context);
        bool changed = false;
        for (const char* const name : names) {
            if (const Reflection::PropertyDescriptor* const p = type.Find(name)) {
                changed = DrawOne(*p, instance, context, ownerLabel) || changed;
            }
        }
        return changed;
    }

    bool InspectorRenderer::Assign(const Reflection::TypeDescriptor& type, void* instance, const json& values,
                                   const DrawContext& context, const std::string& label)
    {
        if (!instance || !values.is_object()) {
            return false;
        }

        auto composite = std::make_unique<Editor::CompositeCommand>(label);
        for (const auto& p : type.properties) {
            if (!p.IsValid() || !p.IsEditable()) {
                continue;
            }
            const auto found = values.find(p.name);
            if (found == values.end()
                || PrefabSystem::SameValue(*found, Reflection::PropertySerializer::PropertyToJson(p, instance))) {
                continue;
            }
            composite->Add(AssignFromJson(p, instance, *found, context, label));
        }

        if (composite->IsEmpty()) {
            return false;
        }
        if (std::unique_ptr<Editor::IEditorCommand> single = composite->ExtractSingle()) {
            Editor::EditorCommandStack::Get().Push(std::move(single));
        } else {
            Editor::EditorCommandStack::Get().Push(std::move(composite));
        }
        return true;
    }

    bool InspectorRenderer::ResetToDefaults(const Reflection::TypeDescriptor& type, void* instance,
                                            const DrawContext& context)
    {
        if (!instance || !context.defaultParameters) {
            return false;
        }

        const std::string ownerLabel = OwnerLabelOf(type, context);
        auto composite = std::make_unique<Editor::CompositeCommand>(ownerLabel + " を既定値へ戻す");
        for (const auto& p : type.properties) {
            if (!p.IsVisible() || !p.IsValid() || !p.IsEditable() || (context.isLocked && context.isLocked(p))) {
                continue;
            }
            const PropertyState state = InspectState(p, instance, context);
            if (!state.modified || !state.defaultValue) {
                continue;
            }
            composite->Add(AssignFromJson(p, instance, *state.defaultValue, context,
                ownerLabel + " の " + p.displayName + " を既定値へ戻す"));
        }

        if (composite->IsEmpty()) {
            return false;
        }
        if (std::unique_ptr<Editor::IEditorCommand> single = composite->ExtractSingle()) {
            Editor::EditorCommandStack::Get().Push(std::move(single));
        } else {
            Editor::EditorCommandStack::Get().Push(std::move(composite));
        }
        return true;
    }

    bool InspectorRenderer::DrawAssetRefPicker(AssetType type, Reflection::AssetRefValue& ref)
    {
        Reflection::PropertyDescriptor descriptor{};
        descriptor.assetType = type;
        return DrawAssetRef(descriptor, ref, nullptr);
    }

    bool InspectorRenderer::DrawAssetPathPicker(AssetType type, std::string& path)
    {
        Reflection::PropertyDescriptor descriptor{};
        descriptor.assetType = type;
        Reflection::AssetRefValue ref{ {}, path };
        if (!DrawAssetRef(descriptor, ref, nullptr)) {
            return false;
        }
        path = ref.path;
        return true;
    }
}

#endif // CORE_EDITOR
