#include "pch.h"
#include "Editor/Scene/ComponentEditing.h"

#ifdef CORE_EDITOR

#include "Editor/Command/EditorCommand.h"
#include "Editor/Command/EditorCommandStack.h"
#include "Editor/ImGui/ImGuiAll.h"
#include "Editor/ImGui/Widgets/EditorBars.h"
#include "Editor/Inspector/ComponentInspectors.h"
#include "Editor/Inspector/InspectorLayout.h"
#include "Editor/Scene/EditorSceneAccess.h"
#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Reflection/PropertySerializer.h"
#include "Reflection/TypeDescriptor.h"
#include "Scene/PrefabSystem.h"
#include "Utility/Logger/Logger.h"
#include "Utility/String/ContainsIgnoreCase.h"
#include "Utility/String/FailWith.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace CoreEngine::ComponentEditing
{
    namespace
    {
        constexpr const char* kAddButtonLabel = "＋ コンポーネント追加";
        constexpr const char* kAddPopupId = "##AddComponentPopup";
        constexpr float kFilterWidth = 280.0f;

        /// @brief 足せる型の一覧を絞り込む文字列
        char sAddFilter[64] = "";

        /// @brief 一覧で選んでいる分類の名前
        std::string sAddCategory;

        /// @brief 分類の欄の幅
        constexpr float kCategoryWidth = 110.0f;

        /// @brief 分類と型の欄の高さに使う行数の上限（超えたら欄の中で送る）
        constexpr std::size_t kMaxVisibleRows = 12;

        /// @brief 付け外しするコンポーネント 1 つ分
        struct Slot
        {
            std::string type;              ///< 型名
            std::size_t position = 0;      ///< 取り外し済みを除いた並びでの位置
            json entry;                    ///< 作り直すときの保存形
            IComponent* instance = nullptr; ///< 最後に付け外しした実体（控えの中を探すときに比べるだけに使う）
        };

        /// @brief 付け外ししたコンポーネントの控えを作る
        Slot MakeSlot(IComponent& component, std::size_t position)
        {
            return Slot{ component.GetTypeName(), position, ComponentHost::SerializeComponent(component), &component };
        }

        /// @brief コンポーネントの付け外しを戻す・やり直すコマンド
        /// @details 相手のオブジェクトは今のシーンから ID で引く。外して控えている実体があればそれを
        ///          同じ位置へ付け直し、無ければ（シーンを組み直した後など）保存形から作り直す。
        class AttachmentCommand final : public Editor::IEditorCommand
        {
        public:
            /// @param attachOnRedo やり直したときに付いた状態になるか（足す操作は true、外す操作は false）
            AttachmentCommand(std::string label, ObjectId objectId, std::vector<Slot> slots, bool attachOnRedo)
                : label_(std::move(label)), objectId_(objectId),
                  slots_(std::move(slots)), attachOnRedo_(attachOnRedo) {}

            void Undo() override { Apply(!attachOnRedo_); }
            void Redo() override { Apply(attachOnRedo_); }
            std::string GetLabel() const override { return label_; }
            bool SurvivesSceneReload() const override { return true; }

        private:
            void Apply(bool attach)
            {
                GameObjectManager* const manager = Editor::SceneAccess::Objects();
                GameObject* const object = manager ? manager->FindObject(objectId_) : nullptr;
                if (!object) {
                    return;
                }

                // 付けるときは前の位置から、外すときは後ろから行う
                if (attach) {
                    for (Slot& slot : slots_) {
                        IComponent* const detached = object->FindDetachedComponent(slot.instance);
                        if (detached && slot.type == detached->GetTypeName() &&
                            object->ReattachComponent(detached, slot.position)) {
                            continue;
                        }
                        slot.instance = object->RestoreComponent(slot.entry, slot.position);
                    }
                } else {
                    for (auto it = slots_.rbegin(); it != slots_.rend(); ++it) {
                        IComponent* const attached = FindAttached(*object, *it);
                        if (!attached) {
                            continue;
                        }
                        it->entry = ComponentHost::SerializeComponent(*attached);
                        object->DetachComponent(attached);
                        it->instance = attached;
                    }
                }
                manager->InvalidateReferences();
            }

            /// @brief 付いているコンポーネントのうち、控えに当たるものを探す
            /// @details 最後に付けた実体が付いていればそれ、無ければ控えの位置にある同じ型、
            ///          それも無ければ最初の同じ型を返す。
            static IComponent* FindAttached(const GameObject& object, const Slot& slot)
            {
                IComponent* sameType = nullptr;
                std::size_t position = 0;
                for (const auto& component : object.GetAllComponents()) {
                    if (!component) {
                        continue;
                    }
                    if (component.get() == slot.instance && slot.type == component->GetTypeName()) {
                        return component.get();
                    }
                    if (slot.type == component->GetTypeName()) {
                        if (position == slot.position) {
                            sameType = component.get();
                        } else if (!sameType) {
                            sameType = component.get();
                        }
                    }
                    ++position;
                }
                return sameType;
            }

            std::string label_;
            ObjectId objectId_{};
            std::vector<Slot> slots_;
            bool attachOnRedo_ = true;
        };

        /// @brief 足す操作で付いたコンポーネント（firstSlot から後ろ）を、1 回の Undo で外せるように積む
        void PushAttachment(GameObject& object, std::size_t firstSlot, std::string label)
        {
            std::vector<Slot> slots;
            const auto& components = object.GetAllComponents();
            for (std::size_t i = firstSlot; i < components.size(); ++i) {
                IComponent* component = components[i].get();
                if (!component) {
                    continue;
                }
                if (const std::optional<std::size_t> position = object.FindComponentPosition(component)) {
                    slots.push_back(MakeSlot(*component, *position));
                }
            }
            if (GameObjectManager* manager = object.GetObjectManager()) {
                manager->InvalidateReferences();
                Editor::EditorCommandStack::Get().Push(std::make_unique<AttachmentCommand>(
                    std::move(label), object.GetObjectId(), std::move(slots), true));
            }
        }

        /// @brief コピーしたコンポーネントの保存形（コピーしていなければ空）
        std::optional<json> sCopiedEntry;

        /// @brief コピーした元の説明（「オブジェクト名 の表示名」）
        std::string sCopiedSource;

        /// @brief 親子を決めるプロパティか（トランスフォームの parent）
        bool IsParentProperty(const Reflection::PropertyDescriptor& property)
        {
            return property.type == Reflection::PropertyType::ObjectRef && property.name == "parent";
        }

        /// @brief 保存形の値をコンポーネントへ流し、値から作るもの（行列・読み込んだ資源など）を作り直させる
        void LoadValues(IComponent& component, const json& entry)
        {
            ComponentHost::LoadComponentEntry(component, entry);
            if (const Reflection::TypeDescriptor* const descriptor = component.GetTypeDescriptor()) {
                for (const Reflection::PropertyDescriptor& property : descriptor->properties) {
                    component.OnPropertyChanged(property);
                }
            }
        }

        /// @brief コピーしたコンポーネントの型名
        std::string CopiedType()
        {
            const auto type = sCopiedEntry->find("type");
            return (type != sCopiedEntry->end() && type->is_string()) ? type->get<std::string>() : std::string{};
        }

        /// @brief 追加の一覧の分類 1 つ
        struct Category
        {
            const char* label;              ///< タブと見出しに出す名前
            std::vector<std::string> types; ///< 並べる型名（この順に出す）
        };

        /// @brief エンジンのコンポーネントの分類（型名の並びがそのまま一覧の並び）
        const std::vector<Category>& EngineCategories()
        {
            static const std::vector<Category> categories = {
                { "基本", { "Transform", "Camera" } },
                { "描画", { "MeshRenderer", "Material", "SpriteRenderer", "SpriteAnimator", "Text3DRenderer", "Animator", "SkeletonSocket", "Terrain", "Scatter", "Decal" } },
                { "環境", { "Light", "SkyBox", "VolumetricCloud", "HeightFog", "FogVolume", "DynamicDiffuseGI", "RayTracedReflection", "RainWeather", "RainPuddleVolume", "PostProcess", "WaterSurface", "WaterProbe", "WaterRippleEmitter" } },
                { "エフェクト", { "VisualEffect", "ParticleSystem", "GpuParticleSystem" } },
                { "物理", { "Collider", "Rigidbody", "CharacterController", "PhysicsMaterial", "Buoyancy", "Cloth", "ClothBody", "ClothSheet" } },
                { "UI", { "RectTransform", "UIImage", "UIText", "UIButton", "UISlider", "UIToggle", "UIMask",
                    "UILayoutGroup", "UILayoutElement", "UIContentSizeFitter", "UIScrollView" } },
                { "音", { "AudioSource", "AudioListener" } },
            };
            return categories;
        }

        /// @brief 登録済みの型を分類に振り分ける
        /// @details エンジンの分類に無いエンジンの型は「その他」、スクリプトのクラスは「スクリプト」へ入れる。
        ///          型が 1 つも無い分類は含めない。
        std::vector<Category> BuildAddCategories()
        {
            const ComponentFactory& factory = ComponentFactory::Get();
            std::vector<Category> result;
            std::vector<std::string> placed;
            for (const Category& category : EngineCategories()) {
                Category filled{ category.label, {} };
                for (const std::string& type : category.types) {
                    if (factory.IsRegistered(type) && !factory.IsRuntimeType(type)) {
                        filled.types.push_back(type);
                        placed.push_back(type);
                    }
                }
                if (!filled.types.empty()) {
                    result.push_back(std::move(filled));
                }
            }

            Category others{ "その他", {} };
            Category scripts{ "スクリプト", {} };
            for (const std::string& type : factory.GetRegisteredTypeNames()) {
                if (factory.IsRuntimeType(type)) {
                    scripts.types.push_back(type);
                } else if (std::find(placed.begin(), placed.end(), type) == placed.end()) {
                    others.types.push_back(type);
                }
            }
            for (Category* rest : { &others, &scripts }) {
                if (!rest->types.empty()) {
                    result.push_back(std::move(*rest));
                }
            }
            return result;
        }

        /// @brief 一覧の列幅
        struct AddColumns
        {
            float name = 0.0f; ///< 表示名の列（型名との間の余白を含む）
            float type = 0.0f; ///< 型名の列
        };

        /// @brief 全分類の表示名と型名で最も長いものに合わせた列幅を求める
        AddColumns MeasureAddColumns(const std::vector<Category>& categories)
        {
            AddColumns columns;
            for (const Category& category : categories) {
                for (const std::string& typeName : category.types) {
                    const std::string displayName = Editor::ComponentInspectors::DisplayNameOf(typeName);
                    columns.name = (std::max)(columns.name, ImGui::CalcTextSize(displayName.c_str()).x);
                    columns.type = (std::max)(columns.type, ImGui::CalcTextSize(typeName.c_str()).x);
                }
            }
            columns.name += ImGui::GetStyle().ItemSpacing.x * 2.0f;
            return columns;
        }

        /// @brief 一覧の 1 行を描き、選ばれたら型名を chosen に入れる
        void DrawAddItem(const GameObject& object, const std::string& typeName, float nameWidth, std::string& chosen)
        {
            const std::string displayName = Editor::ComponentInspectors::DisplayNameOf(typeName);
            std::string reason;
            const bool addable = CanAdd(object, typeName, &reason);
            const std::string label = displayName + "##" + typeName;
            {
                UI::Scope::DisabledScope disabled(!addable);
                if (ImGui::Selectable(label.c_str(), false, 0, ImVec2(nameWidth, 0.0f))) {
                    chosen = typeName;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!addable && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", reason.c_str());
            }
            UI::SameLine();
            UI::Hint(typeName.c_str());
        }

        /// @brief 型の表示名か型名が検索の文字を含むか
        bool MatchesFilter(const std::string& typeName)
        {
            return ContainsIgnoreCase(Editor::ComponentInspectors::DisplayNameOf(typeName), sAddFilter)
                || ContainsIgnoreCase(typeName, sAddFilter);
        }
    }

    bool CanAdd(const GameObject& object, const std::string& typeName, std::string* reason)
    {
        if (!ComponentFactory::Get().IsRegistered(typeName)) {
            return FailWith(reason, "型名から作れない型です");
        }
        for (const auto& slot : object.GetAllComponents()) {
            if (slot && typeName == slot->GetTypeName()) {
                return FailWith(reason, "同じ型のコンポーネントがすでに付いています");
            }
        }

        // 描画のパスとブレンドは 1 つ目の描画コンポーネントで決まるので、2 つ目は付けない
        if (ComponentFactory::Get().IsRenderableType(typeName)) {
            for (const auto& slot : object.GetAllComponents()) {
                if (slot && ComponentFactory::IsRenderable(*slot)) {
                    return FailWith(reason, "描画するコンポーネントは 1 つのオブジェクトに 1 つまでです");
                }
            }
        }
        return true;
    }

    IComponent* Add(GameObject& object, const std::string& typeName)
    {
        std::string reason;
        if (!CanAdd(object, typeName, &reason)) {
            Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System,
                "ComponentEditing: \"{}\" に {} を足せません: {}", object.GetName(), typeName, reason);
            return nullptr;
        }

        // Awake の中で足されるものも含めて、この操作で付いたものを末尾から拾う
        const std::size_t firstSlot = object.GetAllComponents().size();
        IComponent* added = nullptr;
        {
            ComponentHost::DataAttachScope dataScope(object);
            added = object.AttachComponent(ComponentFactory::Get().Create(typeName));
        }
        if (!added) {
            return nullptr;
        }
        const std::string displayName = Editor::ComponentInspectors::DisplayNameOf(*added);
        PushAttachment(object, firstSlot, object.GetName() + " に" + displayName + "を追加");

        Logger::GetInstance().Logf(LogLevel::Info, LogCategory::System,
            "ComponentEditing: \"{}\" に {}（{}）を足しました", object.GetName(), displayName, typeName);
        return added;
    }

    bool CanRemove(const GameObject& object, const IComponent& component, std::string* reason)
    {
        if (component.IsAttachedByCode()) {
            if (reason) {
                *reason = "コードが付けたコンポーネントは外せません（外して保存しても、次の起動でコードが付け直します）";
            }
            return false;
        }

        // 置いた物の中のプレハブの子は、親を持つトランスフォームを外させない
        const std::string_view typeName = component.GetTypeName();
        const GameObjectManager* const manager = object.GetObjectManager();
        if ((typeName == "Transform" || typeName == "RectTransform") &&
            manager && object.IsPrefabChild() && PrefabSystem::FindInstanceRoot(*manager, object)) {
            if (reason) {
                *reason = "プレハブの子の親はこのコンポーネントが持つので外せません。つながりを外すか、プレハブモードで直します";
            }
            return false;
        }

        for (const auto& slot : object.GetAllComponents()) {
            if (!slot || slot.get() == &component || !slot->RequiresComponent(component)) {
                continue;
            }
            if (reason) {
                *reason = "「" + Editor::ComponentInspectors::DisplayNameOf(*slot) + "」が使っているので外せません";
            }
            return false;
        }
        return true;
    }

    bool Remove(GameObject& object, IComponent& component)
    {
        std::string reason;
        if (!CanRemove(object, component, &reason)) {
            Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System,
                "ComponentEditing: \"{}\" の {} を外せません: {}", object.GetName(), component.GetTypeName(), reason);
            return false;
        }

        Slot slot = MakeSlot(component, 0);
        const std::optional<std::size_t> position = object.DetachComponent(&component);
        if (!position) {
            return false;
        }
        slot.position = *position;

        const std::string displayName = Editor::ComponentInspectors::DisplayNameOf(component);
        if (GameObjectManager* manager = object.GetObjectManager()) {
            manager->InvalidateReferences();
            Editor::EditorCommandStack::Get().Push(std::make_unique<AttachmentCommand>(
                object.GetName() + " から" + displayName + "を外す", object.GetObjectId(),
                std::vector<Slot>{ std::move(slot) }, false));
        }

        Logger::GetInstance().Logf(LogLevel::Info, LogCategory::System,
            "ComponentEditing: \"{}\" から {}（{}）を外しました", object.GetName(), displayName,
            component.GetTypeName());
        return true;
    }

    bool SetEnabled(const GameObject& object, IComponent& component, bool enabled)
    {
        if (component.IsEnabled() == enabled) {
            return false;
        }
        component.SetEnabled(enabled);

        const std::string displayName = Editor::ComponentInspectors::DisplayNameOf(component);
        Editor::EditorCommandStack::Get().Push(Editor::MakeComponentValueCommand(
            object.GetName() + " の" + displayName + (enabled ? "を有効にする" : "を無効にする"),
            Editor::ComponentHandle::Of(component), !enabled, enabled,
            [](IComponent& target, bool value) { target.SetEnabled(value); }));
        return true;
    }

    void Copy(const GameObject& object, const IComponent& component)
    {
        sCopiedEntry = ComponentHost::SerializeComponent(component);
        sCopiedSource = object.GetName() + " の" + Editor::ComponentInspectors::DisplayNameOf(component);
        Logger::GetInstance().Logf(LogLevel::Info, LogCategory::System,
            "ComponentEditing: {}（{}）をコピーしました", sCopiedSource, component.GetTypeName());
    }

    std::string DescribeCopied()
    {
        return sCopiedEntry ? sCopiedSource : std::string{};
    }

    bool CanPasteValues(const IComponent& component, std::string* reason)
    {
        if (!sCopiedEntry) {
            return FailWith(reason, "コンポーネントをコピーしていません");
        }
        if (CopiedType() != component.GetTypeName()) {
            return FailWith(reason, "コピーしたのは「" + sCopiedSource + "」です。同じ型のコンポーネントにだけ値を貼り付けられます");
        }
        return true;
    }

    bool PasteValues(GameObject& object, IComponent& component)
    {
        std::string reason;
        if (!CanPasteValues(component, &reason)) {
            Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System,
                "ComponentEditing: \"{}\" の {} に値を貼り付けられません: {}", object.GetName(),
                component.GetTypeName(), reason);
            return false;
        }

        // 有効・無効と親は、貼り付ける側の今のまま残す
        json before = ComponentHost::SerializeComponent(component);
        json entry = *sCopiedEntry;
        entry["enabled"] = component.IsEnabled();
        if (const Reflection::TypeDescriptor* const descriptor = component.GetTypeDescriptor();
            descriptor && entry.contains("parameters") && entry["parameters"].is_object()) {
            void* const instance = component.GetReflectionInstance();
            for (const Reflection::PropertyDescriptor& property : descriptor->properties) {
                if (IsParentProperty(property)) {
                    entry["parameters"][property.name] = Reflection::PropertySerializer::PropertyToJson(property, instance);
                }
            }
        }
        if (entry == before) {
            return false;
        }

        LoadValues(component, entry);
        if (GameObjectManager* manager = object.GetObjectManager()) {
            manager->InvalidateReferences();
        }
        const std::string displayName = Editor::ComponentInspectors::DisplayNameOf(component);
        Editor::EditorCommandStack::Get().Push(std::make_unique<Editor::ComponentStateCommand<IComponent, json>>(
            object.GetName() + " の" + displayName + "に値を貼り付け", component, std::move(before),
            [](IComponent& target) { return ComponentHost::SerializeComponent(target); },
            [](IComponent& target, const json& state) { LoadValues(target, state); }));
        Logger::GetInstance().Logf(LogLevel::Info, LogCategory::System,
            "ComponentEditing: \"{}\" の {} に {} の値を貼り付けました", object.GetName(), displayName, sCopiedSource);
        return true;
    }

    bool CanPasteAsNew(const GameObject& object, std::string* reason)
    {
        if (!sCopiedEntry) {
            return FailWith(reason, "コンポーネントをコピーしていません");
        }
        return CanAdd(object, CopiedType(), reason);
    }

    IComponent* PasteAsNew(GameObject& object)
    {
        std::string reason;
        if (!CanPasteAsNew(object, &reason)) {
            Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System,
                "ComponentEditing: \"{}\" に {} を貼り付けられません: {}", object.GetName(), sCopiedSource, reason);
            return nullptr;
        }

        // 親は写さない（貼り付けた先が、コピーした元の親の子にならないように）
        json entry = *sCopiedEntry;
        const std::string type = CopiedType();
        if (const Reflection::TypeDescriptor* const descriptor = ComponentFactory::Get().FindDescriptor(type);
            descriptor && entry.contains("parameters") && entry["parameters"].is_object()) {
            for (const Reflection::PropertyDescriptor& property : descriptor->properties) {
                if (IsParentProperty(property)) {
                    entry["parameters"].erase(property.name);
                }
            }
        }

        // Awake の中で足されるものも含めて、この操作で付いたものを末尾から拾う
        const std::size_t firstSlot = object.GetAllComponents().size();
        IComponent* added = nullptr;
        {
            ComponentHost::DataAttachScope dataScope(object);
            added = object.RestoreComponent(entry, firstSlot);
        }
        if (!added) {
            return nullptr;
        }
        const std::string displayName = Editor::ComponentInspectors::DisplayNameOf(*added);
        PushAttachment(object, firstSlot, object.GetName() + " に" + displayName + "を貼り付け");
        Logger::GetInstance().Logf(LogLevel::Info, LogCategory::System,
            "ComponentEditing: \"{}\" に {} を新しいコンポーネントとして貼り付けました", object.GetName(), sCopiedSource);
        return added;
    }

    std::string DrawAddButton(const GameObject& object)
    {
        InspectorLayout::AlignToRight(UI::Bar::ButtonWidth(kAddButtonLabel));
        if (UI::Bar::Button(kAddButtonLabel, false)) {
            sAddFilter[0] = '\0';
            ImGui::OpenPopup(kAddPopupId);
        }

        std::string chosen;
        if (auto popup = UI::Scope::PopupScope(kAddPopupId)) {
            if (ImGui::IsWindowAppearing()) {
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(kFilterWidth);
            ImGui::InputTextWithHint("##filter", "型を検索", sAddFilter, sizeof(sAddFilter));
            UI::Separator();

            const std::vector<Category> categories = BuildAddCategories();
            const AddColumns columns = MeasureAddColumns(categories);
            if (sAddFilter[0] == '\0') {
                // 検索していないときは、左に分類を縦に並べ、選んだ分類の型を右に並べる
                const auto selected = std::find_if(categories.begin(), categories.end(),
                    [](const Category& category) { return sAddCategory == category.label; });
                const Category* current = selected != categories.end() ? &*selected
                    : (categories.empty() ? nullptr : &categories.front());

                std::size_t rows = categories.size();
                for (const Category& category : categories) {
                    rows = (std::max)(rows, category.types.size());
                }
                rows = (std::min)(rows, kMaxVisibleRows);
                const float height = ImGui::GetTextLineHeightWithSpacing() * static_cast<float>(rows)
                    + ImGui::GetStyle().WindowPadding.y * 2.0f;

                if (ImGui::BeginChild("##AddCategories", ImVec2(kCategoryWidth, height), ImGuiChildFlags_Borders)) {
                    for (const Category& category : categories) {
                        if (ImGui::Selectable(category.label, current == &category)) {
                            sAddCategory = category.label;
                            current = &category;
                        }
                    }
                }
                ImGui::EndChild();
                UI::SameLine();
                const ImGuiStyle& style = ImGui::GetStyle();
                const float typeListWidth = columns.name + columns.type + style.WindowPadding.x * 2.0f + style.ScrollbarSize;
                if (ImGui::BeginChild("##AddTypes", ImVec2(typeListWidth, height), ImGuiChildFlags_Borders)) {
                    if (current) {
                        for (const std::string& typeName : current->types) {
                            DrawAddItem(object, typeName, columns.name, chosen);
                        }
                    }
                }
                ImGui::EndChild();
            } else {
                // 検索しているときは、当てはまるものを分類の見出しつきで全部並べる
                int shown = 0;
                for (const Category& category : categories) {
                    bool headed = false;
                    for (const std::string& typeName : category.types) {
                        if (!MatchesFilter(typeName)) {
                            continue;
                        }
                        if (!headed) {
                            ImGui::SeparatorText(category.label);
                            headed = true;
                        }
                        DrawAddItem(object, typeName, columns.name, chosen);
                        ++shown;
                    }
                }
                if (shown == 0) {
                    UI::Hint("該当する型がありません");
                }
            }
        }
        return chosen;
    }
}

#endif // CORE_EDITOR
