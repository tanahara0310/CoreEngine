#pragma once

#include "Particle/Emitter/GpuEmitter.h"
#include "Particle/ParticleSystemComponentBase.h"
#include "Reflection/Reflect.h"

#include <cstdint>

namespace CoreEngine
{
    /// @brief 放出・更新・生存管理・描画データの生成をすべて計算シェーダで行うパーティクルのコンポーネント
    /// @details GPU の放出元を 1 本持つ。放出位置は兄弟のトランスフォームのワールド位置。
    class GpuParticleSystemComponent : public ParticleSystemComponentBase
    {
    public:
        /// @brief バッファの容量の上限
        static constexpr uint32_t kMaxParticles = GpuEmitter::kMaxParticles;

        GpuParticleSystemComponent();
        ~GpuParticleSystemComponent() override;

        const char* GetTypeName() const override { return "GpuParticleSystem"; }

        REFLECT_DECLARE(GpuParticleSystemComponent)

        /// @brief GPU の放出元
        GpuEmitter& GetGpuEmitter() { return static_cast<GpuEmitter&>(*emitter_); }
        const GpuEmitter& GetGpuEmitter() const { return static_cast<const GpuEmitter&>(*emitter_); }

        // ===== 統計（読み戻し。数フレーム遅れ） =====

        /// @brief 生存数
        uint32_t GetAliveCount() const { return emitter_->GetAliveCount(); }

        /// @brief フリーリストの残数
        uint32_t GetFreeCount() const { return GetGpuEmitter().GetFreeCount(); }

        /// @brief 生存数の上限（MainModule.maxParticles を容量の範囲に収めた値）
        uint32_t GetEffectiveCapacity() const { return GetGpuEmitter().GetEffectiveCapacity(); }
    };
}
