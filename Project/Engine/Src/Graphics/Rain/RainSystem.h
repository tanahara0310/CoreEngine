#pragma once

#include "Graphics/Rain/RainMap.h"
#include "Graphics/Rain/RainSurfaceRenderer.h"
#include "Math/Vector/Vector3.h"

namespace CoreEngine
{
    class GraphicsCore;
    class ShaderProgramCache;

    /// @brief 今フレームの雨の値
    struct RainState {
        float wetness = 0.0f; ///< 面の濡れ（0 = 乾いている・1 = 濡れきっている）
        float puddles = 0.0f; ///< 水たまりのたまり具合（0 = 無い・1 = 決めた量までたまっている）
        Vector3 mapDirection{ 0.0f, -1.0f, 0.0f }; ///< 雨の地図を作る向き（雨の落ちる向きを粗く刻んだもの。長さ 1）
    };

    /// @brief 雨の状態と、雨を描く計算の持ち主
    class RainSystem
    {
    public:
        /// @brief 描く計算を作る
        /// @return 使えるなら true
        bool Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms);
        bool IsInitialized() const { return isInitialized_; }

        /// @brief 今フレームの値を決める（雨を使うシーンで、毎フレーム呼ぶ）
        void Update();

        /// @brief 今フレームに雨を使う印を落とす（全部の画面を描いた後に呼ぶ）
        void EndFrame() { isActive_ = false; }

        const RainState& GetState() const { return state_; }

        /// @brief 今フレームに濡れた面があるか
        bool HasWetSurface() const { return isActive_ && (state_.wetness > 0.0f || state_.puddles > 0.0f); }

        RainMap& GetMap() { return map_; }
        RainSurfaceRenderer& GetSurfaceRenderer() { return surfaceRenderer_; }

    private:
        RainMap map_;
        RainSurfaceRenderer surfaceRenderer_;
        RainState state_;
        bool isInitialized_ = false;
        bool isActive_ = false; ///< 今フレームに雨を使うか
    };
}
