#pragma once

#include "Math/Vector/Vector2.h"
#include "Math/Vector/Vector3.h"
#include "Math/Vector/Vector4.h"
#include <cstddef>
#include <variant>

/// @file
/// @brief 一時的に変えた CVar の元の値を預かる

namespace CoreEngine
{
    class ICVar;

    /// @brief CVar の値（色は Vector4）
    using CVarValue = std::variant<bool, int, float, Vector2, Vector3, Vector4>;

    /// @brief 一時的に変えた CVar の元の値を預かり、保存には元の値を書かせる
    /// @details 預かっている間、`CVarSerialization::Save` は今の値の代わりに元の値を書く。
    ///          預けた後に別の経路で値が変わったら、その値を本物として預かりをやめる。
    namespace CVarTemporaryValues
    {
        /// @brief cvar の今の値
        CVarValue Read(const ICVar& cvar);

        /// @brief cvar へ値を書く
        /// @return 型が cvar と違えば何もせず false
        bool Write(ICVar& cvar, const CVarValue& value);

        /// @brief 元の値を預かってから値を書く（既に預かっていれば元の値はそのまま）
        /// @return 型が cvar と違えば何もせず false
        bool Assign(ICVar& cvar, const CVarValue& value);

        /// @brief 保存に使う元の値
        /// @return 預かっていなければ nullptr
        const CVarValue* FindSaved(const ICVar& cvar);

        /// @brief 預かっているか
        bool IsTemporary(const ICVar& cvar);

        /// @brief 元の値へ戻して預かりをやめる
        /// @return 預かっていたら true
        bool Restore(ICVar& cvar);

        /// @brief 預かっている全部を元の値へ戻して預かりをやめる
        /// @return 戻した数
        std::size_t RestoreAll();
    }
}
