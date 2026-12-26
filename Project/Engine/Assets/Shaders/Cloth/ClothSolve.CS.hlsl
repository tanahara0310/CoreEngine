#include "../Include/Cloth/ClothConstraintSolve.hlsli"

// 同じ粒子に触らない制約だけのグループを 1 つ解く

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
        gClothPositions[constraint.a] = float4(a.xyz + correction * a.w, a.w);
        gClothPositions[constraint.b] = float4(b.xyz - correction * b.w, b.w);
    }
}
