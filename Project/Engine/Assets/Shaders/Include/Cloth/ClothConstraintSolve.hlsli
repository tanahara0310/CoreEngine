#ifndef CLOTH_CONSTRAINT_SOLVE_HLSLI
#define CLOTH_CONSTRAINT_SOLVE_HLSLI

#include "ClothSimulation.hlsli"

/// @brief 2 つの粒子を決まった距離へ近づける直し
/// @param correction [out] a から b への向きの直し。a へは重さの逆数を掛けて足し、b へは掛けて引く
/// @return 直しがあれば true
bool SolveClothConstraint(ClothConstraint constraint, float4 a, float4 b, out float3 correction)
{
    correction = 0.0f;
    const float inverseMass = a.w + b.w;
    const float3 offset = b.xyz - a.xyz;
    const float distance = length(offset);
    if (inverseMass <= 0.0f || distance < 1.0e-9f)
    {
        return false;
    }

    const uint cloth = constraint.clothAndKind >> kClothConstraintKindBits;
    const uint kind = constraint.clothAndKind & ((1u << kClothConstraintKindBits) - 1u);
    float compliance = gClothInstances[cloth].compliance[kind];
    if (kind == kClothConstraintBend)
    {
        // 粒子の間隔が違っても同じ硬さに見えるよう、長さの 4 乗を掛ける
        const float scale = constraint.restLength * 10.0f;
        compliance *= (scale * scale) * (scale * scale);
    }
    const float dt = gClothPass.stepSeconds;
    correction = offset * ((distance - constraint.restLength)
        / (distance * (inverseMass + compliance / (dt * dt))));
    return true;
}

#endif // CLOTH_CONSTRAINT_SOLVE_HLSLI
