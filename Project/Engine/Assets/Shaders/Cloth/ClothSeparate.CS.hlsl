#include "../Include/Cloth/ClothNeighbors.hlsli"

// 選んだ近くの布の面から、決めた側へ離れる動きを求める（動かすのは ClothFinish）

// 近づく速さを打ち消す分のほかに、離れる速さの上限 [m/s]
static const float kClothSeparationSpeed = 1.0f;
// 重みの合計がこれより小さければ、その分だけ弱く離す（面の縁で、離れる量がなめらかに 0 になる）
static const float kClothFullWeight = 0.3f;

[numthreads(kClothGroupSize, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint groupIndex : SV_GroupIndex)
{
    const uint index = GetClothElement(groupId.x, groupIndex);
    if (index == kClothNoElement)
    {
        return;
    }
    const ClothParticle particle = gClothParticles[index];
    if ((gClothInstances[particle.cloth].flags & kClothInstanceSeparate) == 0)
    {
        return;
    }

    const float4 current = gClothPositions[index];
    const float3 position = current.xyz + gClothInstances[particle.cloth].origin;
    const float3 velocity = gClothVelocities[index].xyz;
    const float3 own = gClothNormals[index].xyz;
    float3 offsetSum = 0.0f;
    float3 velocitySum = 0.0f;
    float weightSum = 0.0f;
    for (uint n = 0; n < kClothNearParticles; ++n)
    {
        const uint near = gClothNearParticles[index * kClothNearParticles + n];
        if (near == kClothNearEnd)
        {
            break;
        }
        const uint other = GetClothNearParticle(near);
        const ClothParticle target = gClothParticles[other];
        const float4 center = gClothPositions[other];
        const ClothFacing facing = MeasureClothFacing(
            position - (center.xyz + gClothInstances[target.cloth].origin), own, gClothNormals[other].xyz,
            (near & kClothNearBehind) != 0, (particle.radius + target.radius) * 0.5f);
        const float depth = GetClothGap(particle, target) - facing.height;
        if (depth <= 0.0f || facing.closeness <= 0.0f)
        {
            continue;
        }

        // 相手も離れるなら、軽い方が大きく動く
        const bool isMutual = (gClothInstances[target.cloth].flags & kClothInstanceSeparate) != 0;
        const float share = current.w / max(current.w + (isMutual ? center.w : 0.0f), 1.0e-12f);
        const float approach = max(dot(gClothVelocities[other].xyz - velocity, facing.normal), 0.0f);
        const float weight = facing.closeness * facing.closeness;
        offsetSum += facing.normal * (min(depth, (approach + kClothSeparationSpeed) * gClothStep.x) * share * weight);
        velocitySum += lerp(velocity, gClothVelocities[other].xyz, share) * weight;
        weightSum += weight;
    }

    ClothSeparation separation = (ClothSeparation) 0;
    if (weightSum > 0.0f)
    {
        separation.offset = offsetSum / max(weightSum, kClothFullWeight);
        separation.velocity = velocitySum / weightSum;
    }
    gClothSeparations[index] = separation;
}
