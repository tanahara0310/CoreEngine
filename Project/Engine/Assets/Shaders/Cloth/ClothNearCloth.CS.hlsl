#include "../Include/Cloth/ClothNeighbors.hlsli"

// フレームの始めに、粒子ごとに、このフレームで触れそうな布の面を近い順に選び、面のどちら側に居させるかを決める

// 粒子 1 個が、格子の中で見る粒子の数の上限
static const uint kClothGridVisits = 1024;
// そのうち、詳しく調べる粒子の数の上限
static const uint kClothCandidates = 64;
// 動く分のほかに、探す範囲に付ける余り [m]
static const float kClothNearClothSlack = 0.01f;
// 骨の動きだけで決まる形で、面からこれより離れていれば、どちら側にあるかが決まる [m]
static const float kClothSideMin = 0.001f;

/// @brief 付いていく先の形での、粒子のまわりの三角形の法線
float3 GetClothTargetNormal(uint index, ClothParticle particle)
{
    const float3 center = gClothTargets[index].to;
    float3 sum = 0.0f;
    for (uint i = 0; i < particle.triangleCount; ++i)
    {
        const uint2 others = gClothTriangles[particle.triangleBegin + i];
        sum += cross(gClothTargets[others.x].to - center, gClothTargets[others.y].to - center);
    }
    return sum / max(length(sum), 1.0e-12f);
}

/// @brief 骨の動きだけで決まる形で、2 つの粒子がすぐ近くで重なっていれば、どちら側かを求める
bool FindClothTargetSide(uint index, ClothParticle particle, uint other, ClothParticle target, out bool isBehind)
{
    isBehind = false;
    if (target.cloth != particle.cloth || (gClothInstances[particle.cloth].flags & kClothInstanceSkinned) == 0)
    {
        return false;
    }
    const float3 normal = BlendClothNormals(GetClothTargetNormal(index, particle), GetClothTargetNormal(other, target));
    const float3 offset = gClothTargets[index].to - gClothTargets[other].to;
    const float height = dot(offset, normal);
    isBehind = height < 0.0f;
    return abs(height) > kClothSideMin && length(offset - normal * height) < particle.radius + target.radius;
}

/// @brief 2 つの粒子の、このフレームで動く分の余り [m]
float GetClothNearMargin(ClothGridNode a, ClothGridNode b)
{
    return min(length(a.velocity - b.velocity) * gClothPass.frameSeconds + kClothNearClothSlack, kClothNearClothMargin);
}

/// @brief 粒子 index が、このフレームで粒子 other の面に触れそうか
/// @param isBehind [out] 今、面の裏の側にいるか
bool IsClothNear(uint index, ClothParticle particle, ClothGridNode node, uint other, ClothGridNode target, out bool isBehind)
{
    const float3 offset = node.position - target.position;
    const float3 own = gClothNormals[index].xyz;
    const float3 normal = gClothNormals[other].xyz;
    isBehind = dot(offset, BlendClothNormals(own, normal)) < 0.0f;

    const ClothParticle otherParticle = gClothParticles[other];
    const float margin = GetClothNearMargin(node, target);
    const float radius = (node.radius + target.radius) * 0.5f;
    const ClothFacing facing = MeasureClothFacing(offset, own, normal, isBehind, radius);
    if (facing.height >= GetClothFullGap(particle, otherParticle) + margin || facing.closeness * radius <= -margin)
    {
        return false;
    }
    return !IsClothSameSurface(particle, otherParticle);
}

[numthreads(kClothGroupSize, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint groupIndex : SV_GroupIndex)
{
    const uint index = GetClothElement(groupId.x, groupIndex);
    if (index == kClothNoElement)
    {
        return;
    }
    const uint begin = index * kClothNearParticles;
    const ClothParticle particle = gClothParticles[index];
    if (IsClothPinned(particle) || (gClothInstances[particle.cloth].flags & kClothInstanceSeparate) == 0)
    {
        gClothNearParticles[begin] = kClothNearEnd;
        return;
    }

    // 前のフレームで選んだ面（どちら側に居たかの記憶）
    const bool hasMemory = (gClothPass.flags & kClothPassForgetSides) == 0
        && (gClothInstances[particle.cloth].flags & kClothInstanceReset) == 0;
    uint previous[kClothNearParticles];
    uint previousCount = 0;
    while (hasMemory && previousCount < kClothNearParticles && gClothNearParticles[begin + previousCount] != kClothNearEnd)
    {
        previous[previousCount] = gClothNearParticles[begin + previousCount];
        ++previousCount;
    }

    // 触れうる近さにいる粒子を集める
    const ClothGridNode node = gClothGridNodes[index];
    const int3 center = GetClothCell(node.position);
    uint candidates[kClothCandidates];
    uint candidateCount = 0;
    uint visits = 0;
    for (uint i = 0; i < 27; ++i)
    {
        const int3 cell = center + int3(i % 3, (i / 3) % 3, i / 9) - 1;
        uint other = gClothGridHeads[HashClothCell(cell)];
        while (other != kClothNoParticle && visits < kClothGridVisits)
        {
            const ClothGridNode target = gClothGridNodes[other];
            const float3 offset = node.position - target.position;
            const float2 reach = float2((node.radius + target.radius) * 0.5f, gClothPass.nearGap)
                + GetClothNearMargin(node, target);
            // 表の番号が同じだけの、別のマスの粒子は除く
            if (dot(offset, offset) < dot(reach, reach) && other != index && candidateCount < kClothCandidates
                && all(GetClothCell(target.position) == cell))
            {
                candidates[candidateCount++] = other;
            }
            other = target.next;
            ++visits;
        }
    }

    // 触れそうな面だけを、近い順に残す（farthest は、残した中でいちばん遠い物）
    float distances[kClothNearParticles];
    uint found[kClothNearParticles];
    uint foundCount = 0;
    uint farthest = 0;
    for (uint c = 0; c < candidateCount; ++c)
    {
        const uint other = candidates[c];
        const ClothGridNode target = gClothGridNodes[other];
        const float distance = length(node.position - target.position);
        bool isBehind;
        if ((foundCount == kClothNearParticles && distance >= distances[farthest])
            || !IsClothNear(index, particle, node, other, target, isBehind))
        {
            continue;
        }
        const uint slot = foundCount < kClothNearParticles ? foundCount++ : farthest;
        distances[slot] = distance;
        found[slot] = PackClothNear(other, isBehind, false);
        farthest = 0;
        for (uint k = 1; k < foundCount; ++k)
        {
            farthest = distances[k] > distances[farthest] ? k : farthest;
        }
    }

    for (uint m = 0; m < foundCount; ++m)
    {
        const uint other = GetClothNearParticle(found[m]);
        bool isBehind;
        const ClothParticle target = gClothParticles[other];
        bool isKnown = FindClothTargetSide(index, particle, other, target, isBehind);
        if (!isKnown)
        {
            isBehind = (found[m] & kClothNearBehind) != 0;
            const float height = dot(node.position - gClothGridNodes[other].position,
                BlendClothNormals(gClothNormals[index].xyz, gClothNormals[other].xyz));
            // 覚えていた側から深くすり抜けていなければ、その側へ戻す
            for (uint k = 0; k < previousCount && abs(height) < (particle.radius + target.radius) * 0.5f; ++k)
            {
                if (GetClothNearParticle(previous[k]) == other)
                {
                    isBehind = (previous[k] & kClothNearBehind) != 0;
                    isKnown = true;
                    break;
                }
            }
        }
        gClothNearParticles[begin + m] = PackClothNear(other, isBehind, isKnown);
    }
    if (foundCount < kClothNearParticles)
    {
        gClothNearParticles[begin + foundCount] = kClothNearEnd;
    }
}
