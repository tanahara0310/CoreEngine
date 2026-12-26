#ifndef CLOTH_COLLISION_HLSLI
#define CLOTH_COLLISION_HLSLI

#include "ClothSimulation.hlsli"

// 布の粒子を、当たる物の外へ押し出す。C++ 側は Graphics/Cloth/ClothGpuTypes.h と一致させること

static const uint kClothTriangleOneSided = 1u << 0; // 表からだけ当たる
static const uint kClothTriangleClosed = 1u << 1;   // 内と外のはっきりした形の三角形

// 閉じた形の中へ入った粒子を、外へ戻す深さの上限 [m]
static const float kClothEmbedLimit = 0.5f;
static const uint kClothNoTriangle = 0xffffffffu;
// 粒子 1 個がフレームの中で調べる三角形の数
static const uint kClothNearTriangles = 8;

/// 球・カプセル・箱。どれも、箱のまわりに半径を付けた形として持つ（球は大きさ 0 の箱、カプセルは Y だけ大きさのある箱）
struct ClothCollider
{
    float3 fromCenter; // フレームの始めの中心（ワールド）
    float radius;
    float3 toCenter;   // フレームの終わりの中心（ワールド）
    float3 fromAxisX;
    float3 fromAxisY;
    float3 toAxisX;
    float3 toAxisY;
    float3 halfExtents;
};

struct ClothCollisionTriangle
{
    float3 a; // ワールド
    uint flags;
    float3 b;
    float3 c;
    float3 normal;
};

StructuredBuffer<ClothCollider> gClothColliders : register(t6);
StructuredBuffer<ClothCollisionTriangle> gClothCollisionTriangles : register(t7);
// 粒子ごとに kClothNearTriangles 個ずつ並べた、近くの三角形の番号（余りは kClothNoTriangle）
RWStructuredBuffer<uint> gClothNearTriangles : register(u8);

/// 当たりを解いている粒子
struct ClothContactState
{
    float3 start;    // この回の始めの位置
    float3 position;
    float3 velocity;
};

struct ClothPose
{
    float3 center;
    float3 axisX;
    float3 axisY;
    float3 axisZ;
};

/// @brief フレームの中の位置 t（0〜1）での、当たる物の置き方
ClothPose EvaluateClothPose(ClothCollider collider, float t)
{
    ClothPose pose;
    pose.center = lerp(collider.fromCenter, collider.toCenter, t);
    pose.axisX = normalize(lerp(collider.fromAxisX, collider.toAxisX, t));
    pose.axisZ = normalize(cross(pose.axisX, lerp(collider.fromAxisY, collider.toAxisY, t)));
    pose.axisY = cross(pose.axisZ, pose.axisX);
    return pose;
}

float3 ToClothPoseLocal(ClothPose pose, float3 position)
{
    const float3 offset = position - pose.center;
    return float3(dot(offset, pose.axisX), dot(offset, pose.axisY), dot(offset, pose.axisZ));
}

float3 RotateFromClothPose(ClothPose pose, float3 local)
{
    return pose.axisX * local.x + pose.axisY * local.y + pose.axisZ * local.z;
}

/// @brief 接触 1 つ分、粒子を表面の外へ押し出し、表面へ向かう速さを消し、横滑りを摩擦で弱める
/// @param normal 押し出す向き
/// @param depth 押し出す距離 [m]
/// @param surfaceVelocity 触れている所の、物の表面の速さ [m/s]
void ResolveClothContact(
    float3 normal, float depth, float3 surfaceVelocity, float friction, inout ClothContactState state)
{
    state.position += normal * depth;
    const float3 relative = state.velocity - surfaceVelocity;
    const float leaving = dot(relative, normal);
    if (leaving >= 0.0f)
    {
        return;
    }
    const float3 slide = relative - normal * leaving;
    const float slideSpeed = length(slide);
    const float kept = max(1.0f + friction * leaving / max(slideSpeed, 1.0e-6f), 0.0f);
    state.position -= slide * ((1.0f - kept) * gClothPass.stepSeconds);
    state.velocity = surfaceVelocity + slide * kept;
}

/// @brief 角を丸めた箱の外へ押し出す
void CollideClothWithShape(ClothCollider collider, float3 origin, float thickness, float friction, inout ClothContactState state)
{
    const ClothPose pose = EvaluateClothPose(collider, gClothPass.stepEnd);
    const float3 local = ToClothPoseLocal(pose, state.position + origin);
    const float3 core = clamp(local, -collider.halfExtents, collider.halfExtents);
    const float3 offset = local - core;
    const float distance = length(offset);

    float3 normal;
    float height;
    if (distance > 1.0e-6f)
    {
        height = distance - collider.radius;
        if (height >= thickness)
        {
            return;
        }
        normal = offset / distance;
    }
    else
    {
        // 箱の中では、入ってきた面へ戻す。入ってきた面が分からなければ、いちばん近い面へ戻す
        const float3 startLocal = ToClothPoseLocal(pose, state.start + origin);
        const float3 startOutside = abs(startLocal) - collider.halfExtents;
        const float3 outside = abs(local) - collider.halfExtents;
        const bool entered = any(startOutside > 0.0f);
        const float3 key = entered ? startOutside : outside;
        const float3 side = entered ? startLocal : local;
        const uint axis = (key.x >= key.y && key.x >= key.z) ? 0 : ((key.y >= key.z) ? 1 : 2);
        normal = 0.0f;
        normal[axis] = side[axis] < 0.0f ? -1.0f : 1.0f;
        height = local[axis] * normal[axis] - collider.halfExtents[axis] - collider.radius;
    }

    const float3 surface = core + normal * collider.radius;
    const ClothPose from = EvaluateClothPose(collider, 0.0f);
    const ClothPose to = EvaluateClothPose(collider, 1.0f);
    const float3 movement = (to.center - from.center) + RotateFromClothPose(to, surface) - RotateFromClothPose(from, surface);
    ResolveClothContact(RotateFromClothPose(pose, normal), thickness - height, movement / gClothPass.frameSeconds, friction, state);
}

/// @brief 三角形の上の、いちばん近い点
/// @param isInside [out] 点が三角形の真上か真下にあるか
float3 ClosestClothTrianglePoint(float3 p, float3 a, float3 b, float3 c, out bool isInside)
{
    isInside = false;
    const float3 ab = b - a;
    const float3 ac = c - a;
    const float3 ap = p - a;
    const float d1 = dot(ab, ap);
    const float d2 = dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f)
    {
        return a;
    }
    const float3 bp = p - b;
    const float d3 = dot(ab, bp);
    const float d4 = dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3)
    {
        return b;
    }
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f)
    {
        return a + ab * (d1 / (d1 - d3));
    }
    const float3 cp = p - c;
    const float d5 = dot(ab, cp);
    const float d6 = dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6)
    {
        return c;
    }
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f)
    {
        return a + ac * (d2 / (d2 - d6));
    }
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f)
    {
        return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    }
    isInside = true;
    const float scale = 1.0f / (va + vb + vc);
    return a + ab * (vb * scale) + ac * (vc * scale);
}

/// @brief 粒子の近くの三角形の外へ押し出す
/// @details 粒子は、この回の始めにいた側へ戻す。閉じた形の中にいる粒子は、いちばん近い面の外へ戻す
void CollideClothWithTriangles(uint index, float3 origin, float thickness, float friction, inout ClothContactState state)
{
    bool isTouched = false;
    uint exitTriangle = kClothNoTriangle; // いちばん近い三角形が、中から見た面のとき、その番号
    float nearestDistance = kClothEmbedLimit;
    for (uint n = index * kClothNearTriangles; n < (index + 1) * kClothNearTriangles; ++n)
    {
        const uint i = gClothNearTriangles[n];
        if (i == kClothNoTriangle)
        {
            break;
        }
        const float3 normal = gClothCollisionTriangles[i].normal;
        const float3 a = gClothCollisionTriangles[i].a - origin;
        const uint flags = gClothCollisionTriangles[i].flags;
        const bool isClosed = (flags & kClothTriangleClosed) != 0;
        const float startHeight = dot(state.start - a, normal);
        const float side = (flags != 0 || startHeight >= 0.0f) ? 1.0f : -1.0f;
        const float height = dot(state.position - a, normal) * side;
        const bool canTouch = height < thickness && startHeight * side >= 0.0f;
        const bool canBeNearest = isClosed && abs(height) < nearestDistance;
        if (!canTouch && !canBeNearest)
        {
            continue;
        }

        bool isInside;
        const float3 closest = ClosestClothTrianglePoint(state.position, a, gClothCollisionTriangles[i].b - origin,
            gClothCollisionTriangles[i].c - origin, isInside);
        const float3 offset = state.position - closest;
        const float distance = length(offset);
        if (canBeNearest && distance < nearestDistance)
        {
            nearestDistance = distance;
            exitTriangle = (isInside && height < 0.0f && startHeight < 0.0f) ? i : kClothNoTriangle;
        }
        if (!canTouch)
        {
            continue;
        }
        if (isInside)
        {
            ResolveClothContact(normal * side, thickness - height, 0.0f, friction, state);
            isTouched = true;
        }
        else if (distance < thickness && distance > 1.0e-6f && (height >= 0.0f || !isClosed))
        {
            ResolveClothContact(offset / distance, thickness - distance, 0.0f, friction, state);
            isTouched = true;
        }
    }
    if (exitTriangle != kClothNoTriangle && !isTouched)
    {
        const float3 normal = gClothCollisionTriangles[exitTriangle].normal;
        const float height = dot(state.position - (gClothCollisionTriangles[exitTriangle].a - origin), normal);
        ResolveClothContact(normal, thickness - height, 0.0f, friction, state);
    }
}

/// @brief 布の近くの、当たる物すべての外へ押し出す
/// @param index 粒子の番号
void CollideClothParticle(uint index, uint cloth, inout ClothContactState state)
{
    const uint colliderBegin = gClothInstances[cloth].colliderBegin;
    const uint colliderCount = gClothInstances[cloth].colliderCount;
    const uint triangleCount = gClothInstances[cloth].collisionTriangleCount;
    if (colliderCount + triangleCount == 0)
    {
        return;
    }
    const float3 origin = gClothInstances[cloth].origin;
    const float thickness = gClothInstances[cloth].thickness;
    const float friction = gClothInstances[cloth].friction;
    if (triangleCount > 0)
    {
        CollideClothWithTriangles(index, origin, thickness, friction, state);
    }
    for (uint i = 0; i < colliderCount; ++i)
    {
        CollideClothWithShape(gClothColliders[colliderBegin + i], origin, thickness, friction, state);
    }
}

#endif // CLOTH_COLLISION_HLSLI
