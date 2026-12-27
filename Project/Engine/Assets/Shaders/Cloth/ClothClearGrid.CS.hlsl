#include "../Include/Cloth/ClothNeighbors.hlsli"

// 近くの布を探す格子を空にする

[numthreads(kClothGroupSize, 1, 1)]
void main(uint3 threadId : SV_DispatchThreadID)
{
    if (threadId.x < gClothPass.count)
    {
        gClothGridHeads[threadId.x] = kClothNoParticle;
    }
}
