#pragma once
#include "Particle/Core/ParticleCurve.h"
#include <array>
#include <optional>

namespace CoreEngine
{
    /// @brief 寿命で変わる値の表の 1 行（GpuParticle.hlsli の ParticleLifetimeRow と同じ・64 バイト）
    struct ParticleLifetimeRow {
        Vector4 sizeSpeed;  ///< 大きさの倍率の 1 つ目・2 つ目、速さの倍率の 1 つ目・2 つ目
        Vector4 rotation;   ///< 回転の速さの倍率の 1 つ目・2 つ目、予備 2 つ
        Vector4 colorMin;   ///< 色の 1 つ目
        Vector4 colorMax;   ///< 色の 2 つ目
    };
    static_assert(sizeof(ParticleLifetimeRow) == 64, "ParticleLifetimeRow は HLSL 側の 64 バイトと一致させること");

    /// @brief 表を焼く元の値（nullptr の値は倍率 1・白で焼く）
    struct ParticleLifetimeSource {
        const ParticleValue* size = nullptr;
        const ParticleValue* speed = nullptr;
        const ParticleValue* rotationSpeed = nullptr;
        const ParticleColorValue* color = nullptr;
    };

    /// @brief 粒の寿命で変わる値（大きさ・速さ・回転の速さの倍率と色）を 64 点に焼いた表
    /// @details CPU の更新も GPU の更新の CS も、この表を同じ式で引く
    class ParticleLifetimeTable {
    public:
        ParticleLifetimeTable();

        /// @brief 元の値が前に焼いたときと違えば焼き直す
        void Refresh(const ParticleLifetimeSource& source);

        /// @brief GPU へ送る 64 行
        const std::array<ParticleLifetimeRow, kParticleCurveSamples>& Rows() const { return rows_; }

        /// @brief 寿命の割合 t での値（seed は粒の乱数）
        float Size(float t, uint32_t seed) const;
        float Speed(float t, uint32_t seed) const;
        float RotationSpeed(float t, uint32_t seed) const;
        Vector4 Color(float t, uint32_t seed) const;

    private:
        /// @brief t の前後の行と、その間の割合
        struct Span {
            const ParticleLifetimeRow* a;
            const ParticleLifetimeRow* b;
            float f;
        };
        Span Locate(float t) const;
        void Bake(const ParticleLifetimeSource& source);

        std::array<ParticleLifetimeRow, kParticleCurveSamples> rows_{};
        std::optional<ParticleValue> size_;
        std::optional<ParticleValue> speed_;
        std::optional<ParticleValue> rotationSpeed_;
        std::optional<ParticleColorValue> color_;
    };
}
