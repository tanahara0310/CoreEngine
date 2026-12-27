#include "../Include/Cloth/ClothCollision.hlsli"

// 解いた位置を、固定粒子と付いていく先から離れてよい距離に収め、当たる物の外へ押し出し、動いた量から速度を求める

static const float kClothMaxSpeed = 100.0f; // [m/s]
// 持ち主からこの距離を超えた粒子は、計算が壊れたとみなす [m]
static const float kClothMaxDistance = 10000.0f;

/// @brief 数でない値か、持ち主から離れすぎた位置か
bool IsClothPositionBroken(float3 position)
{
    return any((asuint(position) & 0x7f800000u) == 0x7f800000u) || any(abs(position) > kClothMaxDistance);
}

/// @brief ほかの布から離し、横滑りを摩擦で弱める
float3 SeparateCloth(float3 position, uint index, float friction)
{
    const ClothSeparation separation = gClothSeparations[index];
    const float depth = length(separation.offset);
    if (depth <= 0.0f)
    {
        return position;
    }
    const float3 normal = separation.offset / depth;
    const float3 movement = position - gClothStart[index].xyz - separation.velocity * gClothStep.x;
    const float3 slide = movement - normal * dot(movement, normal);
    return position + separation.offset - slide * min(friction * depth / max(length(slide), 1.0e-9f), 1.0f);
}

/// @brief 付いていく先から離れてよい距離に収める
float3 LimitClothDistance(float3 position, ClothParticle particle, ClothTarget target)
{
    const float3 center = GetClothTargetPosition(target);
    const float3 offset = position - center;
    const float distance = length(offset);
    const float limit = particle.distanceRatio * gClothInstances[particle.cloth].maxDistance;
    if (distance > limit)
    {
        position = center + offset * (limit / distance);
    }

    // 付いていく先の面より裏へ、決めた距離を超えて入らない（向きの無い布は 0 のベクトルなので動かない）
    const float inside = dot(center - position, target.normal) - gClothInstances[particle.cloth].insideDistance;
    return position + target.normal * max(inside, 0.0f);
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
    const int4 overflow = gClothOverflow[index];
    if (overflow.w > 0)
    {
        gClothOverflow[index] = 0;
    }
    if (IsClothPinned(particle))
    {
        gClothVelocities[index] = 0.0f;
        return;
    }

    const float4 solved = gClothPositions[index];
    float3 position = solved.xyz;
    if (overflow.w > 0)
    {
        position += float3(overflow.xyz) / (kClothOverflowScale * float(overflow.w));
    }

    if ((gClothInstances[particle.cloth].flags & kClothInstanceSeparate) != 0)
    {
        position = SeparateCloth(position, index, gClothInstances[particle.cloth].friction);
    }

    if (particle.tetherAnchor != kClothNoParticle)
    {
        const float3 anchor = gClothPositions[particle.tetherAnchor].xyz;
        const float3 offset = position - anchor;
        const float distance = length(offset);
        const float limit = particle.tetherLength * gClothInstances[particle.cloth].tetherScale;
        if (distance > limit)
        {
            position = anchor + offset * (limit / distance);
        }
    }

    if ((gClothInstances[particle.cloth].flags & kClothInstanceLimited) != 0)
    {
        position = LimitClothDistance(position, particle, gClothTargets[index]);
    }

    float3 velocity = (position - gClothStart[index].xyz) / gClothStep.x;
    if (IsClothPositionBroken(position))
    {
        position = gClothTargets[index].to;
        velocity = 0.0f;
        InterlockedAdd(gClothCounters[particle.cloth], 1);
    }
    else
    {
        ClothContactState contact;
        contact.start = gClothStart[index].xyz;
        contact.position = position;
        contact.velocity = velocity;
        CollideClothParticle(index, particle.cloth, contact);
        position = contact.position;
        velocity = contact.velocity;
    }

    const float speed = length(velocity);
    if (speed > kClothMaxSpeed)
    {
        velocity *= kClothMaxSpeed / speed;
    }

    gClothPositions[index] = float4(position, solved.w);
    gClothVelocities[index] = float4(velocity, 0.0f);
}
