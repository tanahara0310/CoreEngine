#pragma once

#ifdef CORE_EDITOR

#include <string>

namespace CoreEngine
{
    class GameObject;
    class IComponent;

    /// @brief インスペクタからコンポーネントを足す・外す・有効を切り替える操作（どれも Undo に積む）
    namespace ComponentEditing
    {
        /// @brief 型名のコンポーネントを足せるか
        /// @param reason 足せないときの理由を書く先（要らなければ nullptr）
        /// @note ファクトリに載っていて、同じ型がまだ付いていない型だけを足せる。
        bool CanAdd(const GameObject& object, const std::string& typeName, std::string* reason = nullptr);

        /// @brief 型名からコンポーネントを作って足す
        /// @return 足したコンポーネント（足せなければ nullptr）
        /// @note `Awake()` の中で一緒に足されたコンポーネントも、同じ 1 回の Undo で外れる。
        IComponent* Add(GameObject& object, const std::string& typeName);

        /// @brief コンポーネントを外せるか
        /// @param reason 外せないときの理由を書く先（要らなければ nullptr）
        /// @note コードが付けたものと、同じオブジェクトの別のコンポーネントが使っているものは外せない。
        bool CanRemove(const GameObject& object, const IComponent& component, std::string* reason = nullptr);

        /// @brief コンポーネントを外す
        /// @note 実体はオブジェクトが控え、Undo で同じ位置へ付け直す。
        bool Remove(GameObject& object, IComponent& component);

        /// @brief コンポーネントの有効・無効を切り替えて Undo に積む
        /// @return 積んだら true（今と同じなら何もしない）
        bool SetEnabled(const GameObject& object, IComponent& component, bool enabled);

        /// @brief コンポーネントの今の値（有効・無効を含む）を、貼り付け用に控える
        /// @note 控えはエディタを閉じるまで残る（シーンを切り替えても、再生と停止をまたいでも残る）。
        void Copy(const GameObject& object, const IComponent& component);

        /// @brief 控えたコンポーネントの説明（「オブジェクト名 の表示名」。控えていなければ空）
        std::string DescribeCopied();

        /// @brief 控えた値を、このコンポーネントへ貼り付けられるか
        /// @param reason 貼り付けられないときの理由を書く先（要らなければ nullptr）
        /// @note 控えたものと同じ型のコンポーネントにだけ貼り付けられる。
        bool CanPasteValues(const IComponent& component, std::string* reason = nullptr);

        /// @brief 控えた値をコンポーネントへ流して Undo に積む
        /// @return 値が変わったら true
        /// @note 有効・無効と親（トランスフォームの parent）は、貼り付ける側の今のまま残す。
        bool PasteValues(GameObject& object, IComponent& component);

        /// @brief 控えたコンポーネントを、新しいコンポーネントとして足せるか
        /// @param reason 足せないときの理由を書く先（要らなければ nullptr）
        /// @note 足せる条件は `CanAdd` と同じ（同じ型が付いていれば足せない）。
        bool CanPasteAsNew(const GameObject& object, std::string* reason = nullptr);

        /// @brief 控えたコンポーネントを、控えた値のまま足して Undo に積む
        /// @return 足したコンポーネント（足せなければ nullptr）
        /// @note 親（トランスフォームの parent）は写さない。
        IComponent* PasteAsNew(GameObject& object);

        /// @brief 「＋ コンポーネント追加」ボタンと、足せる型の一覧を今の行の右端に描く
        /// @return 一覧で選ばれた型名（選ばれなければ空）
        std::string DrawAddButton(const GameObject& object);
    }
}

#endif // CORE_EDITOR
