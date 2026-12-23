#pragma once

#include "Utility/Lifetime/ScopedRegistration.h"

namespace CoreEngine {
    class EngineSystem;
    class RTReflection;

    /// @brief 物の映り込み（レイトレーシング反射）のエンジン常駐エディタ
    /// @details DebugSubsystem がエンジン寿命で 1 個所有し、シーンに置かれたコンポーネントの
    ///          インスペクタとして中身を描く。よく触る値を上に並べ、残りは CVar の木で出す。
    class RTReflectionEditor {
    public:
        /// @brief インスペクタの出し方を登録する
        void Initialize(EngineSystem& engine);

    private:
        /// @brief インスペクタの中身を描く
        void DrawContent();

        /// @brief 物の映り込みの効果（無ければ nullptr）
        const RTReflection* FindEffect() const;

        EngineSystem* engine_ = nullptr;

        /// @brief インスペクタの出し方の登録（破棄すると外れる）
        ScopedRegistration inspector_;
    };
}
