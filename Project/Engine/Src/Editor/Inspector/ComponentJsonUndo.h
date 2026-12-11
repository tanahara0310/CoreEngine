#pragma once

#ifdef CORE_EDITOR

#include "Editor/Command/EditorCommandStack.h"
#include "Editor/Inspector/ComponentInspectors.h"
#include "Editor/Scene/EditorSceneAccess.h"
#include "GameObject/GameObject.h"
#include "Utility/JsonManager/JsonManager.h"

#include <imgui.h>

#include <functional>
#include <memory>
#include <string>

namespace CoreEngine::Editor::ComponentInspectors
{
    /// @brief 型ごとの欄を描き、編集が終わったら保存データの形の Undo を 1 回積む
    /// @tparam T コンポーネントの型
    /// @param save 今の状態を書き出す（`state` へ書き足す）
    /// @param load 書き出した状態へ戻す
    /// @param draw 欄を描く（値を変えたら true）
    template <class T>
    bool DrawWithJsonUndo(IComponent& component,
                          void (*save)(const T&, json&),
                          void (*load)(T&, const json&),
                          const std::function<bool(T&)>& draw)
    {
        auto& target = static_cast<T&>(component);

        // 同時に編集できる欄は 1 つなので、編集を始める前の値も 1 つだけ控える
        static const IComponent* editing = nullptr;
        static json before;

        const bool alreadyEditing = editing == &component;
        json current = json::object();
        if (!alreadyEditing) {
            save(target, current);
        }
        const bool changed = draw(target);
        if (changed && !alreadyEditing) {
            editing = &component;
            before = std::move(current);
        }
        if (editing == &component && !ImGui::IsAnyItemActive()) {
            editing = nullptr;
            const GameObject* const owner = component.GetOwner();
            std::string label = (owner ? owner->GetName() + " の " : std::string{}) + DisplayNameOf(component);
            EditorCommandStack::Get().Push(std::make_unique<ComponentStateCommand<T, json>>(
                std::move(label), target, std::move(before),
                [save](T& object) {
                    json state = json::object();
                    save(object, state);
                    return state;
                },
                [load](T& object, const json& state) { load(object, state); }));
            before = json{};
        }
        return changed;
    }
}

#endif // CORE_EDITOR
