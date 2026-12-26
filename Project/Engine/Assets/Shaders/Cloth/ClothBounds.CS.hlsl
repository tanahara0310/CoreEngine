#include "../Include/Cloth/ClothSimulation.hlsli"

// 布ごとに、粒子を囲む箱と、いちばん速い粒子の速さを求める

// 1m あたりの整数の値
static const float kClothBoundsScale = 1024.0f;
// 布 1 枚の値の数（箱の小さい側 xyz・速さ・箱の大きい側 xyz・空き）
static const uint kClothBoundsStride = 8;

RWStructuredBuffer<int> gClothBounds : register(u7);

[numthreads(kClothGroupSize, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint index = dispatchId.x;
    if (index >= gClothPass.count)
    {
        return;
    }

    const uint base = gClothParticles[index].cloth * kClothBoundsStride;
    const float3 position = gClothStart[index].xyz * kClothBoundsScale;
    const int3 low = int3(floor(position));
    const int3 high = int3(ceil(position));
    for (uint axis = 0; axis < 3; ++axis)
    {
        InterlockedMin(gClothBounds[base + axis], low[axis]);
        InterlockedMax(gClothBounds[base + 4 + axis], high[axis]);
    }
    InterlockedMax(gClothBounds[base + 3], int(ceil(length(gClothVelocities[index].xyz) * kClothBoundsScale)));
}
