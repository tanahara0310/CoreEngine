#pragma once

#include "Utility/Lifetime/ScopedRegistration.h"

namespace CoreEngine {
    /// @brief 雨のエンジン常駐エディタ
    /// @details DebugSubsystem がエンジン寿命で 1 個所有し、シーンに置かれたコンポーネントの
    ///          インスペクタとして中身を描く。よく触る値を上に並べ、残りは CVar の木で出す。
    class RainEditor {
    public:
        /// @brief インスペクタの出し方を登録する
        void Initialize();

    private:
        /// @brief インスペクタの中身を描く
        void DrawContent();

        /// @brief インスペクタの出し方の登録（破棄すると外れる）
        ScopedRegistration inspector_;
    };
}
