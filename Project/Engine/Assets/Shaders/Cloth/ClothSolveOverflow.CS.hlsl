#include "../Include/Cloth/ClothConstraintSolve.hlsli"

// グループに入らない制約の直しを、粒子ごとに足し合わせる（平均して当てるのは ClothFinish）

/// @brief 1 つの制約で動かす距離の上限 [m]
static const float kClothOverflowLimit = 0.25f;

void AddClothCorrection(uint index, float3 correction)
{
    const int3 value = int3(clamp(correction, -kClothOverflowLimit, kClothOverflowLimit) * kClothOverflowScale);
    InterlockedAdd(gClothOverflow[index].x, value.x);
    InterlockedAdd(gClothOverflow[index].y, value.y);
    InterlockedAdd(gClothOverflow[index].z, value.z);
    InterlockedAdd(gClothOverflow[index].w, 1);
}

[numthreads(kClothGroupSize, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint groupIndex : SV_GroupIndex)
{
    const uint index = GetClothElement(groupId.x, groupIndex);
    if (index == kClothNoElement)
    {
        return;
    }

    const ClothConstraint constraint = gClothConstraints[index];
    const float4 a = gClothPositions[constraint.a];
    const float4 b = gClothPositions[constraint.b];
    float3 correction;
    if (SolveClothConstraint(constraint, a, b, correction))
    {
        AddClothCorrection(constraint.a, correction * a.w);
        AddClothCorrection(constraint.b, -correction * b.w);
    }
}
