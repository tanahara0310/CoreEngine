#pragma once

#include "Graphics/Rain/RainDropRenderer.h"
#include "Graphics/Rain/RainMap.h"
#include "Graphics/Rain/RainRippleMap.h"
#include "Graphics/Rain/RainSimulation.h"
#include "Graphics/Rain/RainSurfaceRenderer.h"
#include "Math/Vector/Vector3.h"

namespace CoreEngine
{
    class GraphicsCore;
    class ShaderProgramCache;

    /// @brief 今フレームの雨の値
    struct RainState {
        RainWeather weather; ///< 雨の強さと濡れ具合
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
        void Update(const RainWeather& weather);

        /// @brief 今フレームに雨を使う印を落とす（全部の画面を描いた後に呼ぶ）
        void EndFrame() { isActive_ = false; }

        const RainState& GetState() const { return state_; }

        /// @brief 今フレームに濡れた面があるか（降っている間は、乾いていても濡れ始める）
        bool HasWetSurface() const { return isActive_ && (IsRaining() || state_.weather.wetness > 0.0f || state_.weather.puddles > 0.0f); }

        /// @brief 今フレームに雨が降っているか
        bool IsRaining() const { return isActive_ && state_.weather.amount > 0.0f; }

        RainMap& GetMap() { return map_; }
        RainRippleMap& GetRippleMap() { return rippleMap_; }
        RainSurfaceRenderer& GetSurfaceRenderer() { return surfaceRenderer_; }
        RainDropRenderer& GetDropRenderer() { return dropRenderer_; }

    private:
        RainMap map_;
        RainRippleMap rippleMap_;
        RainSurfaceRenderer surfaceRenderer_;
        RainDropRenderer dropRenderer_;
        RainState state_;
        bool isInitialized_ = false;
        bool isActive_ = false; ///< 今フレームに雨を使うか
    };
}
