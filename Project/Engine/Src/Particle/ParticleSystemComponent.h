#pragma once

#include "Graphics/Asset/AssetRef.h"
#include "Graphics/RayTracing/RTObjectSettings.h"
#include "Math/MathCore.h"
#include "Particle/Emitter/CpuEmitter.h"
#include "Particle/ParticleSystemComponentBase.h"
#include "Reflection/Reflect.h"

#include <cstdint>
#include <string>

namespace CoreEngine
{
    class ModelResource;

    /// @brief CPU で粒を更新して描くパーティクルのコンポーネント（大量の粒は GpuParticleSystemComponent）
    /// @details CPU の放出元を 1 本持つ。放出位置は兄弟のトランスフォームのワールド位置。
    ///          モジュールの値はプリセットと同じ形で保存する。
    ///          モデルを指すと、板ポリの代わりにそのモデルを粒として描く。
    class ParticleSystemComponent : public ParticleSystemComponentBase
    {
    public:
        /// @brief インスタンスバッファの容量
        static constexpr uint32_t kNumMaxInstance = CpuEmitter::kNumMaxInstance;

        using Statistics = CpuEmitter::Statistics;

        ParticleSystemComponent();
        ~ParticleSystemComponent() override;

        const char* GetTypeName() const override { return "ParticleSystem"; }

        REFLECT_DECLARE(ParticleSystemComponent)

        /// @brief CPU の放出元
        CpuEmitter& GetCpuEmitter() { return static_cast<CpuEmitter&>(*emitter_); }
        const CpuEmitter& GetCpuEmitter() const { return static_cast<const CpuEmitter&>(*emitter_); }

        // ===== 再生 =====

        /// @brief 生きている粒を全部消す
        void Clear() { emitter_->Clear(); }

        /// @brief 指定した数の粒をすぐに出す
        void Emit(uint32_t count);

        /// @brief 放出が止まり、粒が全部消えたか
        bool IsFinished() const { return emitter_->IsFinished(); }

        // ===== モデル =====

        /// @brief 粒として描くモデルをパスかファイル名で指す（空なら板ポリに戻す）
        void SetModel(const std::string& modelPath) { GetCpuEmitter().SetModel(modelPath); }

        Reflection::AssetRefValue GetModelAsset() const { return GetCpuEmitter().GetModelAsset(); }
        void SetModelAsset(const Reflection::AssetRefValue& value) { GetCpuEmitter().SetModelAsset(value); }

        /// @brief 粒として描くモデル（板ポリなら nullptr）
        ModelResource* GetModelResource() const { return GetCpuEmitter().GetModelResource(); }

        /// @brief モデルを粒として描くか
        bool IsModelParticle() const { return GetCpuEmitter().IsModelParticle(); }

        // ===== レイトレーシング（モデルの粒だけ） =====

        /// @brief レイトレーシングの設定（TLAS に載せるか・影を落とすか・反射と屈折に映るか）
        const RTObjectSettings& GetRayTracingSettings() const { return rayTracing_; }
        bool IsRayTracingEnabled() const { return rayTracing_.enabled; }
        void SetRayTracingEnabled(bool enabled) { rayTracing_.enabled = enabled; }
        RTVisibility GetCastShadows() const { return rayTracing_.castShadows; }
        void SetCastShadows(RTVisibility value) { rayTracing_.castShadows = value; }
        RTVisibility GetVisibleInReflections() const { return rayTracing_.reflected; }
        void SetVisibleInReflections(RTVisibility value) { rayTracing_.reflected = value; }

        /// @brief 生存中の粒のワールド行列を書き出す（モデルの粒だけ。レイトレーシングに使う）
        /// @return 書き出した数
        uint32_t CollectWorldMatrices(Matrix4x4* outMatrices, uint32_t maxCount) const
        {
            return GetCpuEmitter().CollectWorldMatrices(outMatrices, maxCount);
        }

        // ===== 統計 =====

        uint32_t GetParticleCount() const { return emitter_->GetAliveCount(); }

        /// @brief 生存数の上限（メインモジュールの最大数とバッファ容量の小さい方）
        uint32_t GetMaxParticleCount() const { return GetCpuEmitter().GetMaxParticleCount(); }

        const Statistics& GetStatistics() const { return GetCpuEmitter().GetStatistics(); }
        void ResetStatistics() { GetCpuEmitter().ResetStatistics(); }

    private:
        RTObjectSettings rayTracing_;
    };
}
