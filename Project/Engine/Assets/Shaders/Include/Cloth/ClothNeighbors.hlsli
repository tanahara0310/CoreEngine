#ifndef CLOTH_NEIGHBORS_HLSLI
#define CLOTH_NEIGHBORS_HLSLI

#include "ClothSimulation.hlsli"
#include "../Common/Octahedral.hlsli"

// 近くの布を探す格子と、粒子ごとに選んだ近くの面。C++ 側は Graphics/Cloth/ClothGpuTypes.h と一致させること
// 粒子 1 個を、法線を向いた円い面（半径は ClothParticle::radius）とみなす。
// 2 つの粒子は、測る向き・側・離れる距離が、いつもお互いに反対になるように決める（押し合う力が釣り合う）

// 粒子 1 個がフレームの中で離れる、ほかの粒子の面の数
static const uint kClothNearParticles = 12;
// 近くの面を探す範囲に、動く分として付ける余りの上限 [m]
static const float kClothNearClothMargin = 0.05f;
// 一覧の終わり
static const uint kClothNearEnd = 0;
// ひとつながりの布の面の上で、最初の形でこれより近い粒子どうしは離さない（面の半径の合計に対する比）
static const float kClothSameSurfaceRatio = 1.2f;
// 粒子を結ぶ向きと面のなす角の正弦がこれより大きければ、面の上のとなりではなく、重なった別の所とみなす
static const float kClothSameSurfaceSlope = 0.7f;
// 面の裏の側に居させる印
static const uint kClothNearBehind = 1u << 31;

// 側が、前のフレームから続いているか、骨の動きだけで決まる形から分かっている印
static const uint kClothNearKnown = 1u << 30;

/// 格子に入れた粒子
struct ClothGridNode
{
    float3 position; // ワールドの位置
    uint next;       // 同じマスの次の粒子
    float3 velocity; // 速度 [m/s]
    float radius;    // 粒子のまわりの円い面の半径 [m]
};

// 粒子ごとに kClothNearParticles 個ずつ並べた、近くの面（粒子の番号 + 1 と印。余りは kClothNearEnd）
RWStructuredBuffer<uint> gClothNearParticles : register(u13);
RWStructuredBuffer<uint> gClothGridHeads : register(u14); // マスの表ごとの、最初の粒子
RWStructuredBuffer<ClothGridNode> gClothGridNodes : register(u15);

uint PackClothNear(uint particle, bool isBehind, bool isKnown)
{
    return (particle + 1) | (isBehind ? kClothNearBehind : 0) | (isKnown ? kClothNearKnown : 0);
}

uint GetClothNearParticle(uint near)
{
    return (near & ~(kClothNearBehind | kClothNearKnown)) - 1;
}

/// @brief ワールドの位置が入るマス
int3 GetClothCell(float3 position)
{
    return int3(floor(position / gClothPass.gridCell));
}

/// @brief マスの、表の中の番号
uint HashClothCell(int3 cell)
{
    const uint3 value = uint3(cell) * uint3(73856093u, 19349663u, 83492791u);
    return (value.x ^ value.y ^ value.z) & gClothPass.gridMask;
}

/// @brief 最初の形での、同じ布の粒子 b から a への向き [m]
float3 GetClothRestOffset(ClothParticle a, ClothParticle b)
{
    return mul(a.restPosition - b.restPosition, (float3x3) gClothInstances[a.cloth].world);
}

/// @brief 2 枚の布の面を離す距離 [m]
float GetClothFullGap(ClothParticle a, ClothParticle b)
{
    return max(gClothInstances[a.cloth].clothGap, gClothInstances[b.cloth].clothGap)
        + gClothInstances[a.cloth].layerDepth + gClothInstances[b.cloth].layerDepth;
}

/// @brief 2 つの粒子の面を離す距離 [m]（同じ布では、最初の形の距離まで）
float GetClothGap(ClothParticle a, ClothParticle b)
{
    const float gap = GetClothFullGap(a, b);
    return (a.cloth == b.cloth) ? min(gap, length(GetClothRestOffset(a, b))) : gap;
}

/// @brief 2 つの面の法線の中間（相手の法線の側を向く）。曲がった面の上でも、間の距離が正しく測れる
float3 BlendClothNormals(float3 own, float3 other)
{
    const float3 sum = other + own * (dot(own, other) < 0.0f ? -1.0f : 1.0f);
    return sum / max(length(sum), 1.0e-6f);
}

/// @brief 最初の形の法線（ワールドの向き）
float3 GetClothRestNormal(ClothParticle particle)
{
    const float2 packed = float2(int2(particle.restNormal << 16, particle.restNormal) >> 16) / 32767.0f;
    return normalize(mul(OctahedralDecode(packed), (float3x3) gClothInstances[particle.cloth].world));
}

/// @brief ひとつながりの布の、面の上のすぐ近くどうしか（離さない組か）
/// @details 近くても、面の上のずれより高さの差が大きければ、最初から重なっている別の所とみなす
bool IsClothSameSurface(ClothParticle a, ClothParticle b)
{
    if (a.sheet != b.sheet)
    {
        return false;
    }
    const float3 offset = GetClothRestOffset(a, b);
    const float distance = length(offset);
    if (distance >= kClothSameSurfaceRatio * (a.radius + b.radius))
    {
        return false;
    }
    const float height = dot(offset, BlendClothNormals(GetClothRestNormal(a), GetClothRestNormal(b)));
    return abs(height) < distance * kClothSameSurfaceSlope;
}

/// 2 つの粒子の、面の間のようす
struct ClothFacing
{
    float3 normal;   // 相手の面から離れる向き
    float height;    // その向きに測った距離 [m]
    float closeness; // 面の中心どうしの近さ（真上で 1、面の半径だけ横へずれると 0）
};

/// @brief 粒子を結ぶ向きの、面の法線に沿った側の向き。面の上へずれているほど短い
float3 WeighClothNormal(float3 offset, float3 normal, float radius)
{
    const float height = dot(offset, normal);
    const float closeness = saturate(1.0f - length(offset - normal * height) / max(radius, 1.0e-6f));
    return normal * (closeness * closeness * (height < 0.0f ? -1.0f : 1.0f));
}

/// @param offset 相手から自分への向き [m]
/// @param isBehind 相手の面の裏の側に居させるか
/// @param radius 2 つの面の半径の平均 [m]
ClothFacing MeasureClothFacing(float3 offset, float3 own, float3 other, bool isBehind, float radius)
{
    // 面どうしが直角に近ければ、片方の縁がもう片方の面に近づいているとみなし、面の側の法線を使う
    const float parallel = dot(own, other);
    const float3 middle = BlendClothNormals(own, other) * (isBehind ? -1.0f : 1.0f);
    const float3 edge = WeighClothNormal(offset, own, radius) + WeighClothNormal(offset, other, radius);
    const float3 mixed = lerp(edge / max(length(edge), 1.0e-6f), middle, saturate(2.0f * parallel * parallel));

    ClothFacing facing;
    facing.normal = mixed / max(length(mixed), 1.0e-6f);
    facing.height = dot(offset, facing.normal);
    facing.closeness = 1.0f - length(offset - facing.normal * facing.height) / max(radius, 1.0e-6f);
    return facing;
}

#endif // CLOTH_NEIGHBORS_HLSLI
