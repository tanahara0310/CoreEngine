#include "../Include/Cloth/ClothCollision.hlsli"

// フレームの始めに、粒子ごとに、このフレームで触れそうな三角形を近い順に選ぶ

// 選ぶ範囲に付ける余り [m] と、フレームの中で速くなる分の見込み [m/s]
static const float kClothNearMargin = 0.03f;
static const float kClothNearExtraSpeed = 1.0f;

[numthreads(kClothGroupSize, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint groupIndex : SV_GroupIndex)
{
    const uint index = GetClothElement(groupId.x, groupIndex);
    if (index == kClothNoElement)
    {
        return;
    }

    float distances[kClothNearTriangles];
    uint triangles[kClothNearTriangles];
    for (uint n = 0; n < kClothNearTriangles; ++n)
    {
        distances[n] = 1.0e30f;
        triangles[n] = kClothNoTriangle;
    }

    const ClothParticle particle = gClothParticles[index];
    const uint begin = gClothInstances[particle.cloth].collisionTriangleBegin;
    const uint count = IsClothPinned(particle) ? 0 : gClothInstances[particle.cloth].collisionTriangleCount;
    const float3 origin = gClothInstances[particle.cloth].origin;
    const float3 velocity = gClothVelocities[index].xyz;
    const float speed = length(velocity) + 0.25f * length(gClothInstances[particle.cloth].wind) + kClothNearExtraSpeed;
    const float reach = gClothInstances[particle.cloth].thickness + kClothNearMargin + speed * gClothPass.frameSeconds;
    const float3 from = gClothStart[index].xyz + origin;
    const float3 to = from + velocity * gClothPass.frameSeconds;

    uint farthest = 0;
    for (uint i = begin; i < begin + count; ++i)
    {
        const float3 normal = gClothCollisionTriangles[i].normal;
        const float3 a = gClothCollisionTriangles[i].a;
        const float fromHeight = dot(from - a, normal);
        const float toHeight = dot(to - a, normal);
        const bool isCrossed = fromHeight * toHeight < 0.0f;
        const bool isClosed = (gClothCollisionTriangles[i].flags & kClothTriangleClosed) != 0;
        const float limit = min(isClosed ? max(reach, kClothEmbedLimit) : reach, distances[farthest]);
        if (!isCrossed && min(abs(fromHeight), abs(toHeight)) >= limit)
        {
            continue;
        }

        // 面を横切るならその所、横切らないなら近い方の端で距離を測る
        const float t = isCrossed ? fromHeight / (fromHeight - toHeight) : (abs(toHeight) < abs(fromHeight) ? 1.0f : 0.0f);
        const float3 position = lerp(from, to, t);
        bool isInside;
        const float3 closest = ClosestClothTrianglePoint(position, a, gClothCollisionTriangles[i].b, gClothCollisionTriangles[i].c, isInside);
        const float distance = length(position - closest);
        if (distance >= limit)
        {
            continue;
        }

        distances[farthest] = distance;
        triangles[farthest] = i;
        for (uint k = 0; k < kClothNearTriangles; ++k)
        {
            farthest = distances[k] > distances[farthest] ? k : farthest;
        }
    }

    // 空きが後ろに集まるように詰める
    uint next = index * kClothNearTriangles;
    for (uint m = 0; m < kClothNearTriangles; ++m)
    {
        if (triangles[m] != kClothNoTriangle)
        {
            gClothNearTriangles[next++] = triangles[m];
        }
    }
    if (next < (index + 1) * kClothNearTriangles)
    {
        gClothNearTriangles[next] = kClothNoTriangle;
    }
}
