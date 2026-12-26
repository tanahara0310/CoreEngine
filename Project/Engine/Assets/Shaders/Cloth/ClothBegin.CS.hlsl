#include "../Include/Cloth/ClothSimulation.hlsli"

// フレームの始めに、粒子を今の計算の座標へ移す。最初の形から始める布は、付いていく先に置く

static const float kClothFirstSway = 0.03f; // [m/s]

/// @brief 最初の形から始めるときの速度。平らな布が平らなまま釣り合わないように、場所ごとに違う向きへごく小さく動かす
float3 MakeFirstVelocity(float3 restPosition)
{
    return kClothFirstSway * sin(restPosition.yzx * 5.3f + restPosition.zxy * 3.7f + float3(0.0f, 2.0f, 4.0f));
}

[numthreads(kClothGroupSize, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint groupIndex : SV_GroupIndex)
{
    const uint index = GetClothElement(groupId.x, groupIndex);
    if (index == kClothNoElement)
    {
        return;
    }

    const ClothParticle particle = gClothParticles[index];
    const uint flags = gClothInstances[particle.cloth].flags;

    float3 position;
    float3 velocity;
    float3 previousLocal;
    if ((flags & kClothInstanceReset) != 0)
    {
        position = gClothTargets[index].to;
        velocity = MakeFirstVelocity(particle.restPosition);
        previousLocal = mul(float4(position, 1.0f), gClothInstances[particle.cloth].toLocal).xyz;
    }
    else
    {
        const float4x4 carry = gClothInstances[particle.cloth].carry;
        const float4 previous = float4(gClothStart[index].xyz, 1.0f);
        previousLocal = mul(previous, gClothInstances[particle.cloth].previousToLocal).xyz;
        position = mul(previous, carry).xyz;
        velocity = mul(gClothVelocities[index].xyz, (float3x3) carry);
        if ((flags & kClothInstanceClearVelocity) != 0)
        {
            velocity = 0.0f;
        }
        if ((flags & kClothInstanceResume) != 0)
        {
            position += gClothTargets[index].to - gClothTargets[index].from;
            gClothTargets[index].from = gClothTargets[index].to;
            previousLocal = mul(float4(position, 1.0f), gClothInstances[particle.cloth].toLocal).xyz;
        }
    }

    const float inverseMass = IsClothPinned(particle)
        ? 0.0f : gClothInstances[particle.cloth].inverseDensity / particle.area;
    gClothStart[index] = float4(position, inverseMass);
    gClothVelocities[index] = float4(velocity, 0.0f);
    gClothPreviousLocals[index] = float4(previousLocal, 1.0f);
}
