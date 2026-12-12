#pragma once

#include "Utility/Lifetime/ScopedRegistration.h"

namespace CoreEngine {
    class EngineSystem;
    class RTDynamicDiffuseGI;

    /// @brief 動く光の照り返し（DDGI）のエンジン常駐エディタ
    /// @details DebugSubsystem がエンジン寿命で 1 個所有し、シーンに置かれたコンポーネントの
    ///          インスペクタとして中身を描く。よく触る値を上に並べ、残りは CVar の木で出す。
    class DDGIEditor {
    public:
        /// @brief インスペクタの出し方を登録する
        void Initialize(EngineSystem& engine);

    private:
        /// @brief インスペクタの中身を描く
        void DrawContent();

        /// @brief DDGI の効果（無ければ nullptr）
        const RTDynamicDiffuseGI* FindEffect() const;

        EngineSystem* engine_ = nullptr;

        /// @brief インスペクタの出し方の登録（破棄すると外れる）
        ScopedRegistration inspector_;
    };
}
