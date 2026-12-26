#include "../Include/Cloth/ClothSimulation.hlsli"

// 粗い布の粒子の法線を求める。付いて行く頂点が、面の丸みと向きに使う

[numthreads(kClothGroupSize, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint groupIndex : SV_GroupIndex)
{
    const uint index = GetClothElement(groupId.x, groupIndex);
    if (index == kClothNoElement)
    {
        return;
    }
    const float3 sum = SumClothNormals(index, gClothParticles[index]);
    gClothNormals[index] = float4(sum / max(length(sum), 1.0e-12f), 0.0f);
}
