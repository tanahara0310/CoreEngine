#include "pch.h"
#include "Editor/Inspector/ObjectInspector.h"

#ifdef CORE_EDITOR

#include "Editor/External/ExternalCodeEditor.h"
#include "Editor/ImGui/EditorTheme.h"
#include "Editor/ImGui/ImGuiAll.h"
#include "Editor/ImGui/Widgets/EditorBars.h"
#include "Editor/Inspector/ComponentInspectors.h"
#include "Editor/Inspector/InspectorLayout.h"
#include "Editor/Inspector/InspectorRenderer.h"
#include "Editor/Inspector/TagField.h"
#include "Editor/Scene/ComponentEditing.h"
#include "Editor/Scene/EditorSceneAccess.h"
#include "Editor/Scene/ObjectEditing.h"
#include "Editor/Scene/PrefabEditing.h"
#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Reflection/TypeDescriptor.h"
#include "Scene/PrefabSystem.h"
#include "Utility/Logger/Logger.h"
#include "Utility/String/CopyToBuffer.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>

namespace CoreEngine::Editor::ObjectInspector
{
    namespace
    {
        /// オブジェクトの ⋮ のメニュー
        constexpr const char* kObjectMenuId = "##objectMenu";

        /// プレハブの行の右クリックのメニュー
        constexpr const char* kPrefabMenuId = "##prefabMenu";

        /// タグの行の右クリックのメニュー（プレハブから作ったものだけ）
        constexpr const char* kTagMenuId = "##tagMenu";

        /// コンポーネントの ⋮ のメニュー
        constexpr const char* kComponentMenuId = "##componentMenu";

        /// スクリプトのセクションの末尾のボタン
        constexpr const char* kOpenScriptLabel = "◇ スクリプトを開く";

        /// 名前の入力欄で打ち始める前の名前
        std::string sNameBeforeEdit;

        /// @brief パスからフォルダと拡張子を除いた名前（UTF-8 のまま扱う）
        std::string StemOf(const std::string& path)
        {
            const std::size_t slash = path.find_last_of("/\\");
            std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
            const std::size_t dot = name.find_last_of('.');
            if (dot != std::string::npos && dot > 0) {
                name.resize(dot);
            }
            return name;
        }

        /// @brief 置いた物の 1 体が見比べる相手（プレハブの根か子）
        struct PrefabBase
        {
            /// 属する置いた物の根（プレハブの根でも子でもなければ nullptr）
            GameObject* root = nullptr;

            /// 見比べるタグと構成（プレハブを読めない・その番号がプレハブに無ければ nullptr）
            const PrefabSystem::PrefabContents* contents = nullptr;

            /// 中の参照をその組の ID へ付け替えた中身の置き場
            std::optional<PrefabSystem::PrefabContents> resolved;
        };

        /// @brief オブジェクトが見比べる相手を探す
        void FindPrefabBase(const GameObject& object, PrefabBase& base)
        {
            const GameObjectManager* const manager = object.GetObjectManager();
            base.root = manager ? PrefabSystem::FindInstanceRoot(*manager, object) : nullptr;
            if (!base.root) {
                return;
            }

            // 中に参照を持たないプレハブの根は、読み込んだ中身をそのまま見比べる
            const Reflection::AssetRefValue prefab = base.root->GetPrefab().GetValue();
            if (base.root == &object && !PrefabSystem::HasReferences(prefab)) {
                base.contents = PrefabSystem::Load(prefab);
                return;
            }
            base.resolved = PrefabSystem::ResolveBase(*manager, object);
            base.contents = base.resolved ? &*base.resolved : nullptr;
        }

        /// @brief タグの行を描く（プレハブから作ったもので、プレハブと違えば左端に線を引く）
        /// @return 値が変更されたら true
        bool DrawTagRow(GameObject& object, const PrefabBase& base)
        {
            const PrefabSystem::PrefabContents* const prefab = base.contents;
            const bool overridden = prefab && prefab->tag != object.GetTag();

            const ImVec2 rowStart = ImGui::GetCursorScreenPos();
            const bool labelHovered = InspectorLayout::BeginRow("Tag", Theme::kTextDim, prefab ? kTagMenuId : nullptr);
            std::string tag = object.GetTag();
            const bool changed = TagField::Draw(tag) && ObjectEditing::SetTag(object, tag);
            if (overridden) {
                ImGui::GetWindowDrawList()->AddRectFilled(
                    ImVec2(rowStart.x - 4.0f, rowStart.y), ImVec2(rowStart.x - 1.0f, ImGui::GetItemRectMax().y),
                    ImGui::GetColorU32(Theme::kAccent));
            }
            if (labelHovered) {
                ImGui::SetTooltip(prefab ? "スクリプトの CompareTag・FindObjectsWithTag で見分ける名札\n右クリックでプレハブの操作"
                                         : "スクリプトの CompareTag・FindObjectsWithTag で見分ける名札");
            }

            if (prefab && ImGui::BeginPopup(kTagMenuId)) {
                ImGui::TextDisabled("タグ（プレハブでは %s）", prefab->tag.c_str());
                ImGui::Separator();
                const std::string prefabTag = prefab->tag;
                if (ImGui::MenuItem("プレハブの値に戻す", nullptr, false, overridden)) {
                    ObjectEditing::SetTag(object, prefabTag);
                }
                GameObjectManager* const manager = object.GetObjectManager();
                if (ImGui::MenuItem("このタグをプレハブへ適用", nullptr, false, overridden && manager != nullptr)) {
                    PrefabEditing::ApplyTag(*manager, object);
                }
                ImGui::EndPopup();
            }
            return changed;
        }

        /// @brief 先頭の行（種類の記号・有効・名前・⋮）と、タグとプレハブの行を描く
        /// @return 値が変更されたら true
        bool DrawHeader(GameObject& object, const Callbacks& callbacks, const PrefabBase& base)
        {
            bool changed = false;
            const ImGuiStyle& style = ImGui::GetStyle();

            // 種類の記号（プレハブから作ったものは ◈）
            ImGui::AlignTextToFramePadding();
            if (object.IsPrefabInstance()) {
                ImGui::TextColored(Theme::kAccentHover, "◈");
            } else {
                ImGui::TextColored(Theme::kTextDim, "◆");
            }

            // 有効
            ImGui::SameLine();
            bool active = object.IsActive();
            if (ImGui::Checkbox("##active", &active)) {
                ObjectEditing::SetActive(object, active);
                changed = true;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", active ? "有効（外すと更新も描画もしない）" : "無効（入れると動く）");
            }

            // 名前（右端に ⋮ の場所を残す）
            const float menuWidth = ImGui::CalcTextSize("⋮").x + style.FramePadding.x * 2.0f;
            ImGui::SameLine();
            ImGui::SetNextItemWidth((std::max)(1.0f, ImGui::GetContentRegionAvail().x - menuWidth - style.ItemSpacing.x));
            char nameBuf[128];
            const std::string& shownName = object.GetName().empty() ? object.GetSerializeKey() : object.GetName();
            CopyToBuffer(nameBuf, shownName);
            const std::string nameBeforeInput = object.GetName();
            if (ImGui::InputText("##objName", nameBuf, sizeof(nameBuf))) {
                object.SetName(nameBuf);
                changed = true;
            }
            // 打っている間は名前をそのまま書き換え、入力欄を離れたときに打ち始める前からの変更を 1 回の操作として積む
            if (ImGui::IsItemActivated()) {
                sNameBeforeEdit = nameBeforeInput;
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                ObjectEditing::Rename(object, sNameBeforeEdit, object.GetName());
            }

            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, Theme::kTransparent);
            if (ImGui::Button("⋮##objectMenuButton", ImVec2(menuWidth, 0.0f))) {
                ImGui::OpenPopup(kObjectMenuId);
            }
            ImGui::PopStyleColor();
            if (ImGui::BeginPopup(kObjectMenuId)) {
                const bool canSave = object.IsSerializeEnabled() && !object.GetSerializeKey().empty() &&
                    static_cast<bool>(callbacks.saveObject);
                if (ImGui::MenuItem("このオブジェクトだけ保存", nullptr, false, canSave)) {
                    callbacks.saveObject(object);
                }
                ImGui::EndPopup();
            }

            changed |= DrawTagRow(object, base);

            // Game ビューのクリックで選ぶか
            const bool pickLabelHovered = InspectorLayout::BeginRow("選択", Theme::kTextDim);
            bool pickable = object.IsPickable();
            if (ImGui::Checkbox("クリックで選ぶ##pickable", &pickable)) {
                changed |= ObjectEditing::SetPickable(object, pickable);
            }
            if (pickLabelHovered || ImGui::IsItemHovered()) {
                ImGui::SetTooltip("外すと、Game ビューのクリックでは選ばれず、奥の物が選ばれる\nヒエラルキーからはいつでも選べる");
            }

            // プレハブから作ったものは、元のプレハブを参照の欄で出す（プレハブの子は、根のプレハブと根の名前）
            if (GameObject* const root = base.root) {
                const bool isChild = root != &object;
                const std::string path = root->GetPrefab().GetPath();
                const std::string detail = isChild
                    ? std::string(root->GetDisplayName()) + " の子"
                    : InspectorLayout::ShortId(root->GetPrefab().GetGuid());
                const bool labelHovered = InspectorLayout::BeginRow("Prefab", Theme::kTextDim, kPrefabMenuId);
                const bool fieldHovered = InspectorLayout::ReferenceField(
                    InspectorLayout::AssetGlyph(AssetType::Prefab), StemOf(path).c_str(), detail.c_str());
                ImGui::OpenPopupOnItemClick(kPrefabMenuId, ImGuiPopupFlags_MouseButtonRight);
                if (labelHovered || fieldHovered) {
                    ImGui::SetTooltip(isChild ? "%s\n右クリックでプレハブの操作（根に対して働きます）"
                                              : "%s\n右クリックでプレハブの操作", path.c_str());
                }
                if (ImGui::BeginPopup(kPrefabMenuId)) {
                    ImGui::TextDisabled("%s", path.c_str());
                    ImGui::Separator();
                    GameObjectManager* const manager = object.GetObjectManager();
                    if (ImGui::MenuItem("プレハブへ適用", nullptr, false, manager != nullptr)) {
                        PrefabEditing::ApplyObject(*manager, *root);
                    }
                    if (ImGui::MenuItem("プレハブとのつながりを外す")) {
                        PrefabEditing::Unlink(*root);
                    }
                    ImGui::EndPopup();
                }
            }
            return changed;
        }

        /// @brief コンポーネントのメニューで選ばれ、全部のセクションを描き終えてから行う操作
        struct ComponentRequests
        {
            IComponent* remove = nullptr;      ///< 外すコンポーネント
            IComponent* pasteValues = nullptr; ///< コピーした値を貼り付けるコンポーネント
            bool pasteAsNew = false;           ///< コピーしたコンポーネントを新しく足すか
        };

        /// @brief メニューの項目にカーソルがあれば説明を出す（選べない項目でも出す）
        void MenuItemTooltip(const std::string& text)
        {
            if (!text.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", text.c_str());
            }
        }

        /// @brief コンポーネント 1 個のセクション（見出しと中身）を描く
        /// @param requests メニューで選ばれた操作を書く先
        /// @return 値が変更されたら true
        bool DrawComponentSection(GameObject& object, IComponent& component, ComponentRequests& requests,
                                  const PrefabBase& base)
        {
            bool changed = false;
            PushImGuiId(component);

            ComponentFactory& factory = ComponentFactory::Get();
            const std::string typeName = component.GetTypeName();
            const std::string displayName = ComponentInspectors::DisplayNameOf(component);
            const ComponentInspectors::Entry* const inspector = ComponentInspectors::Find(component);
            const bool isScript = factory.IsRuntimeType(typeName);
            const std::filesystem::path sourceFile = isScript ? factory.GetSourceFile(typeName) : std::filesystem::path{};
            const std::string tag = sourceFile.empty() ? std::string("AS")
                : Logger::GetInstance().PathToUtf8(sourceFile.filename());

            // 見出し
            bool enabled = component.IsEnabled();
            bool enabledChanged = false;
            InspectorLayout::SectionHeader header;
            header.name = displayName.c_str();
            header.origin = isScript ? InspectorLayout::Origin::Script : InspectorLayout::Origin::Native;
            header.enabled = &enabled;
            header.tag = isScript ? tag.c_str() : nullptr;
            header.menuId = kComponentMenuId;
            const bool open = InspectorLayout::DrawSectionHeader(header, enabledChanged);
            if (enabledChanged) {
                ComponentEditing::SetEnabled(object, component, enabled);
                changed = true;
            }

            // 記述子を持つ型は、中身を描くのと既定値へ戻すのに同じ文脈を使う
            const Reflection::TypeDescriptor* const descriptor = component.GetTypeDescriptor();
            GameObjectManager* const manager = object.GetObjectManager();
            InspectorRenderer::DrawContext context;
            json prefabParameters;
            if (descriptor) {
                IComponent* const raw = &component;
                context.label = object.GetName() + " の " + displayName;
                context.owner = raw;
                context.objects = manager;
                context.onChanged = [raw](const Reflection::PropertyDescriptor& property) {
                    raw->OnPropertyChanged(property);
                    };
                context.resolveComponent = [handle = ComponentHandle::Of(*raw)] {
                    return handle.Resolve();
                    };
                context.defaultParameters = factory.GetDefaultParameters(typeName);

                // プレハブの中の親子は、置いた物では付け替えさせない
                if (base.root && base.root != &object) {
                    context.isLocked = [](const Reflection::PropertyDescriptor& property) {
                        return property.type == Reflection::PropertyType::ObjectRef && property.name == "parent";
                        };
                    context.lockedReason = "プレハブの中の親子は、置いた物では変えられません。\nつながりを外すか、プレハブモードで直します";
                }

                // プレハブから作ったオブジェクトは、プレハブでのこのコンポーネントの値と見比べる
                if (base.contents) {
                    const json* const prefabComponents = &base.contents->components;
                    const std::optional<std::size_t> prefabIndex =
                        PrefabSystem::FindComponentIndex(*prefabComponents, object, *raw);
                    if (prefabIndex) {
                        const json& entry = (*prefabComponents)[*prefabIndex];
                        prefabParameters = (entry.contains("parameters") && entry.at("parameters").is_object())
                            ? entry.at("parameters") : json::object();
                        context.prefabParameters = &prefabParameters;
                        if (manager) {
                            GameObject* const target = &object;
                            context.applyToPrefab = [manager, target, raw](const Reflection::PropertyDescriptor& property) {
                                PrefabEditing::ApplyProperty(*manager, *target, *raw, property);
                                };
                        }
                    }
                }
            }

            // ⋮ と右クリックのメニュー
            if (ImGui::BeginPopup(kComponentMenuId)) {
                ImGui::TextDisabled("%s", typeName.c_str());
                ImGui::Separator();
                if (ImGui::MenuItem("既定値へ戻す", nullptr, false, descriptor && context.defaultParameters)) {
                    changed = InspectorRenderer::ResetToDefaults(*descriptor, component.GetReflectionInstance(), context)
                        || changed;
                }
                if (isScript && ImGui::MenuItem("スクリプトを開く", nullptr, false, !sourceFile.empty())) {
                    OpenInCodeEditor(sourceFile);
                }
                ImGui::Separator();
                if (ImGui::MenuItem("コンポーネントをコピー")) {
                    ComponentEditing::Copy(object, component);
                }
                const std::string copied = ComponentEditing::DescribeCopied();
                std::string pasteReason;
                const bool canPasteValues = ComponentEditing::CanPasteValues(component, &pasteReason);
                if (ImGui::MenuItem("値を貼り付け", nullptr, false, canPasteValues)) {
                    requests.pasteValues = &component;
                }
                MenuItemTooltip(canPasteValues
                    ? "「" + copied + "」の値で上書きします。\n有効・無効と親子は今のままです"
                    : pasteReason);
                const bool canPasteAsNew = ComponentEditing::CanPasteAsNew(object, &pasteReason);
                if (ImGui::MenuItem("新しいコンポーネントとして貼り付け", nullptr, false, canPasteAsNew)) {
                    requests.pasteAsNew = true;
                }
                MenuItemTooltip(canPasteAsNew
                    ? "「" + copied + "」を、値ごとこのオブジェクトに足します"
                    : pasteReason);
                ImGui::Separator();
                std::string reason;
                const bool removable = ComponentEditing::CanRemove(object, component, &reason);
                if (ImGui::MenuItem("外す", nullptr, false, removable)) {
                    requests.remove = &component;
                }
                MenuItemTooltip(removable ? std::string{} : reason);
                ImGui::EndPopup();
            }

            if (open) {
                // 中身の有無は、値が変わったかではなくカーソルが進んだかで見る
                const float cursorBefore = ImGui::GetCursorPosY();

                const auto drawDefault = [&]() {
                    bool defaultChanged = false;
                    if (descriptor) {
                        defaultChanged |= (inspector && inspector->drawProperties)
                            ? inspector->drawProperties(component, context)
                            : InspectorRenderer::Draw(*descriptor, component.GetReflectionInstance(), context);
                    }
                    // 記述子で描けない欄（記述子を持たない型は全部、一部だけを載せた型は残り）
                    if (inspector && inspector->drawBody && (!descriptor || descriptor->partial)) {
                        defaultChanged |= inspector->drawBody(component);
                    }
                    return defaultChanged;
                    };
                // スクリプトで中身を描く型（CustomEditor）は、既定の欄を描くかもスクリプトが決める
                if (const ComponentInspectors::CustomDraw* const custom = ComponentInspectors::FindCustomDraw(component)) {
                    changed |= (*custom)(object, component, drawDefault);
                } else {
                    changed |= drawDefault();
                }
                if (inspector && inspector->drawExtra) {
                    inspector->drawExtra(component);
                }

                if (ImGui::GetCursorPosY() <= cursorBefore) {
                    UI::Hint("編集できる項目はありません");
                }

                if (isScript) {
                    InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kOpenScriptLabel));
                    const bool canOpen = !sourceFile.empty();
                    if (UI::Bar::Button(kOpenScriptLabel, false,
                            canOpen ? "VS Code で開く" : "スクリプトのファイルが分かりません", canOpen)) {
                        OpenInCodeEditor(sourceFile);
                    }
                }
                ImGui::Spacing();
            }

            ImGui::PopID();
            return changed;
        }
    }

    bool Draw(GameObject& object, const Callbacks& callbacks)
    {
        bool changed = false;
        PushImGuiId(object);

        // 破棄待ちのオブジェクトは赤で出す
        const bool marked = object.IsMarkedForDestroy();
        if (marked) {
            ImGui::PushStyleColor(ImGuiCol_Text, Theme::kError);
        }

        // プレハブの根か子なら、見比べる相手を 1 回だけ探す
        PrefabBase prefabBase;
        FindPrefabBase(object, prefabBase);

        changed |= DrawHeader(object, callbacks, prefabBase);
        ImGui::Spacing();

        // コンポーネントのセクション（トランスフォーム系を先頭に並べる。外す・貼り付けるのは全部を描き終えてから行う）
        ComponentRequests requests;
        for (const bool firstPass : { true, false }) {
            for (const auto& component : object.GetAllComponents()) {
                if (!component || !ComponentInspectors::IsShown(*component)) {
                    continue;
                }
                if (ComponentInspectors::IsShownFirst(*component) == firstPass) {
                    changed |= DrawComponentSection(object, *component, requests, prefabBase);
                }
            }
        }
        if (requests.remove && ComponentEditing::Remove(object, *requests.remove)) {
            changed = true;
        }
        if (requests.pasteValues && ComponentEditing::PasteValues(object, *requests.pasteValues)) {
            changed = true;
        }
        if (requests.pasteAsNew && ComponentEditing::PasteAsNew(object) != nullptr) {
            changed = true;
        }

        // コンポーネント追加（右寄せ）
        ImGui::Spacing();
        if (const std::string addType = ComponentEditing::DrawAddButton(object); !addType.empty()) {
            changed |= ComponentEditing::Add(object, addType) != nullptr;
        }

        if (marked) {
            ImGui::PopStyleColor();
        }
        ImGui::PopID();
        return changed;
    }
}

#endif // CORE_EDITOR
