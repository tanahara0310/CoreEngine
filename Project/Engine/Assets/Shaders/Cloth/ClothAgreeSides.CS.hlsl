#include "../Include/Cloth/ClothNeighbors.hlsli"

// お互いを選んだ 2 つの粒子で、どちら側に居るかをそろえる（押し合う力が釣り合うように）

[numthreads(kClothGroupSize, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint groupIndex : SV_GroupIndex)
{
    const uint index = GetClothElement(groupId.x, groupIndex);
    if (index == kClothNoElement)
    {
        return;
    }
    for (uint n = 0; n < kClothNearParticles; ++n)
    {
        const uint near = gClothNearParticles[index * kClothNearParticles + n];
        if (near == kClothNearEnd)
        {
            break;
        }
        const uint other = GetClothNearParticle(near);
        for (uint k = 0; k < kClothNearParticles; ++k)
        {
            const uint theirs = gClothNearParticles[other * kClothNearParticles + k];
            if (theirs == kClothNearEnd)
            {
                break;
            }
            if (GetClothNearParticle(theirs) != index)
            {
                continue;
            }
            // 側が分かっている方に合わせる。どちらも同じなら、番号の小さい方に合わせる（書き換えるのは 2 つのうち片方だけ）
            const bool isKnown = (near & kClothNearKnown) != 0;
            const bool isTheirsKnown = (theirs & kClothNearKnown) != 0;
            if ((isKnown == isTheirsKnown) ? (other < index) : isTheirsKnown)
            {
                // 面が同じ向きなら、片方から見た表は、もう片方から見た裏になる
                const bool isOpposed = dot(gClothNormals[index].xyz, gClothNormals[other].xyz) < 0.0f;
                const bool isBehind = ((theirs & kClothNearBehind) != 0) == isOpposed;
                gClothNearParticles[index * kClothNearParticles + n] = PackClothNear(other, isBehind, isKnown);
            }
            break;
        }
    }
}
