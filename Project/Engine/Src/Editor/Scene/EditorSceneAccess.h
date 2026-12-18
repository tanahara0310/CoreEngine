#pragma once

#ifdef CORE_EDITOR

#include "Editor/Command/EditorCommand.h"
#include "GameObject/Component/Core/IComponent.h"
#include "GameObject/ObjectId.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace CoreEngine
{
    class EngineSystem;
    class GameObject;
    class GameObjectManager;
    class SceneDebugEditor;
}

namespace CoreEngine::Editor
{
    /// @brief Undo / Redo が、今開いているシーンを引く口
    namespace SceneAccess
    {
        /// @brief 引く先のエンジンを設定する（nullptr で外す）
        void Bind(EngineSystem* engine);

        /// @brief 引く先のエンジン（設定していなければ nullptr）
        EngineSystem* Engine();

        /// @brief 今のシーンのオブジェクト（シーンが無ければ nullptr）
        GameObjectManager* Objects();

        /// @brief 今のシーンのエディタ（無ければ nullptr）
        SceneDebugEditor* SceneEditor();

        /// @brief 今のシーンから ID でオブジェクトを引く（無ければ nullptr）
        GameObject* FindObject(ObjectId id);

        /// @brief オブジェクトを選んでいたら選択を外す
        void Deselect(const GameObject& object);

        /// @brief UI を並べる処理が子の四角を書き換えたら、直前の操作を取り消すときに一緒に戻す
        /// @param enabled false で戻さなくする
        void KeepLayoutChangesInUndo(bool enabled);
    }

    /// @brief シーンを組み直しても同じコンポーネントを指す目印
    /// @details オブジェクトの ID と、型名が同じコンポーネントの中での順番で引く。
    struct ComponentHandle
    {
        ObjectId object{};
        std::string type;
        std::size_t ordinal = 0;

        /// @brief 付いているコンポーネントの目印を作る
        static ComponentHandle Of(const IComponent& component);

        /// @brief 今のシーンから引く（無ければ nullptr）
        IComponent* Resolve() const;
    };

    /// @brief オブジェクトの ID を ImGui の ID スタックへ 1 つ積む（ImGui::PopID で外す）
    /// @details シーンを組み直しても同じ ID になり、行や見出しの開閉が引き継がれる。ID の無いオブジェクトはアドレスで積む。
    void PushImGuiId(const GameObject& object);

    /// @brief コンポーネントの型名と、同じ型の中での順番を ImGui の ID スタックへ 1 つ積む（ImGui::PopID で外す）
    /// @details 持ち主のオブジェクトの ID の下で使う。持ち主の無いコンポーネントはアドレスで積む。
    void PushImGuiId(const IComponent& component);

    /// @brief オブジェクトの前と後の値を持ち、ID で今のシーンから引き直して書き込むコマンドを作る
    /// @param apply 引いたオブジェクトと値を受けて書き込む処理（GameObject&, const T& を受ける）
    /// @note シーンの保存対象を変え、シーンを組み直した後も使える操作になる
    template <class T, class Apply>
    std::unique_ptr<IEditorCommand> MakeObjectValueCommand(std::string label, ObjectId id, T before, T after,
                                                           Apply apply)
    {
        return MakeValueCommand(std::move(label), std::move(before), std::move(after),
            [id, apply = std::move(apply)](const T& value) {
                if (GameObject* const target = SceneAccess::FindObject(id)) {
                    apply(*target, value);
                }
            },
            true, true);
    }

    /// @brief コンポーネントの前と後の値を持ち、目印で今のシーンから引き直して書き込むコマンドを作る
    /// @param apply 引いたコンポーネントと値を受けて書き込む処理（IComponent&, const T& を受ける）
    /// @note シーンの保存対象を変え、シーンを組み直した後も使える操作になる
    template <class T, class Apply>
    std::unique_ptr<IEditorCommand> MakeComponentValueCommand(std::string label, ComponentHandle handle,
                                                              T before, T after, Apply apply)
    {
        return MakeValueCommand(std::move(label), std::move(before), std::move(after),
            [handle = std::move(handle), apply = std::move(apply)](const T& value) {
                if (IComponent* const target = handle.Resolve()) {
                    apply(*target, value);
                }
            },
            true, true);
    }

    /// @brief 状態まるごとで戻す操作のうち、相手のコンポーネントを今のシーンから引き直すもの
    /// @tparam TComponent 相手のコンポーネントの型
    /// @tparam TState 状態の型（コピー可能であること）
    /// @note 変更した後の状態は、最初に戻すときに控える。
    template <class TComponent, class TState>
    class ComponentStateCommand final : public IEditorCommand
    {
    public:
        using Capture = std::function<TState(TComponent&)>;
        using Restore = std::function<void(TComponent&, const TState&)>;

        ComponentStateCommand(std::string label, const TComponent& component, TState before,
                              Capture capture, Restore restore)
            : label_(std::move(label)), handle_(ComponentHandle::Of(component)), before_(std::move(before)),
              capture_(std::move(capture)), restore_(std::move(restore)) {}

        void Undo() override
        {
            TComponent* const target = Resolve();
            if (!target) { return; }
            after_ = capture_(*target);
            hasAfter_ = true;
            restore_(*target, before_);
        }

        void Redo() override
        {
            TComponent* const target = Resolve();
            if (!target || !hasAfter_) { return; }
            restore_(*target, after_);
        }

        std::string GetLabel() const override { return label_; }
        bool SurvivesSceneReload() const override { return true; }

    private:
        TComponent* Resolve() const { return dynamic_cast<TComponent*>(handle_.Resolve()); }

        std::string label_;
        ComponentHandle handle_;
        TState before_{};
        TState after_{};
        bool hasAfter_ = false;
        Capture capture_;
        Restore restore_;
    };
}

#endif // CORE_EDITOR
