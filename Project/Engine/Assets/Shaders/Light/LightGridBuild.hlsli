#ifndef LIGHT_GRID_BUILD_HLSLI
#define LIGHT_GRID_BUILD_HLSLI

// ============================================================
// ライトの格子の升ごとに、届くライトの印を書く計算
// 4x4x4 の升をひとまとめにした箱で先にふるいに掛け、残ったライトだけを升ごとに調べる。
// 使う側は GetLightGridBox() を 1 つ書いてから BuildLightGridCell() を呼ぶ
// ============================================================

#include "../Include/Lighting/LightGrid.hlsli"

/// @brief ライト 1 灯の光が届く範囲（C++ 側 LightGrid.cpp の Bounds と一致させる）
struct LightGridBounds
{
    float3 center;    // 範囲を囲む球の中心（格子の座標）
    float radius;     // 球の半径 [m]
    float3 direction; // スポットの向き・エリアの法線（格子の座標）
    float cosOuter;   // スポットの外角の cos
    float sinOuter;   // スポットの外角の sin
    uint type;        // kLightType*
    float2 padding;
};

/// @brief 格子を作る定数（C++ 側 LightGrid.cpp の BuildConstants と一致させる）
struct LightGridBuildConstants
{
    uint3 gridSize;      // 升の数（まわり用は奥行きの方向に段を並べた数）
    uint lightCount;
    float2 tileToNdc;    // 升 1 つの NDC での大きさ
    float sliceScale;    // LightCounts::gridSliceScale と同じ値
    float sliceBias;     // LightCounts::gridSliceBias と同じ値
    float4 projection0;  // 射影行列の _11, _22, _31, _32
    float4 projection1;  // 射影行列の _41, _42, _34, _44
    float farthest;      // いちばん奥の段が届く奥行き [m]
    float3 padding;
};

/// @brief 升の箱
struct LightGridBox
{
    float3 center;
    float3 extent; // 半分の大きさ
};

ConstantBuffer<LightGridBuildConstants> gLightGridBuild : register(b0);
StructuredBuffer<LightGridBounds> gLightGridBounds : register(t0);
RWStructuredBuffer<uint> gLightGridCells : register(u0);

/// @brief 升の並び [first, last) を囲む箱
LightGridBox GetLightGridBox(uint3 first, uint3 last);

/// @brief まとめた升の 1 辺の升の数
static const uint kLightGridBlockSize = 4u;

groupshared uint gsBlockLights[kLightGridMaskWords];

/// @brief ライトの光が箱に届きうるか
bool LightReachesBox(LightGridBounds light, LightGridBox box)
{
    const float3 toBox = box.center - light.center;
    const float3 outside = max(abs(toBox) - box.extent, 0.0f);
    if (dot(outside, outside) > light.radius * light.radius)
    {
        return false;
    }
    if (light.type == kLightTypePoint)
    {
        return true;
    }
    const float boxRadius = length(box.extent);
    const float along = dot(toBox, light.direction);
    if (light.type == kLightTypeArea)
    {
        // 発光面の裏には届かない
        return along > -boxRadius;
    }
    // 箱を囲む球と、円すいの側面との距離
    const float across = sqrt(max(dot(toBox, toBox) - along * along, 0.0f));
    return light.cosOuter * across - light.sinOuter * along <= boxRadius
        && (light.cosOuter < 0.0f || along > -boxRadius);
}

/// @brief 升 1 つの印を書く
void BuildLightGridCell(uint3 cell, uint3 groupId, uint groupIndex)
{
    const uint3 gridSize = gLightGridBuild.gridSize;
    if (groupIndex < kLightGridMaskWords)
    {
        gsBlockLights[groupIndex] = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    const uint3 blockFirst = groupId * kLightGridBlockSize;
    const LightGridBox block = GetLightGridBox(blockFirst, min(blockFirst + kLightGridBlockSize, gridSize));
    const uint threadCount = kLightGridBlockSize * kLightGridBlockSize * kLightGridBlockSize;
    for (uint i = groupIndex; i < gLightGridBuild.lightCount; i += threadCount)
    {
        if (LightReachesBox(gLightGridBounds[i], block))
        {
            InterlockedOr(gsBlockLights[i / 32u], 1u << (i % 32u));
        }
    }
    GroupMemoryBarrierWithGroupSync();

    if (any(cell >= gridSize))
    {
        return;
    }
    const LightGridBox box = GetLightGridBox(cell, cell + 1u);
    const uint offset = ((cell.z * gridSize.y + cell.y) * gridSize.x + cell.x) * kLightGridCellStride;
    uint usedWords = 0u;
    for (uint word = 0u; word < kLightGridMaskWords; ++word)
    {
        uint candidates = gsBlockLights[word];
        uint reached = 0u;
        while (candidates != 0u)
        {
            const uint bit = firstbitlow(candidates);
            candidates &= candidates - 1u;
            if (LightReachesBox(gLightGridBounds[word * 32u + bit], box))
            {
                reached |= 1u << bit;
            }
        }
        if (reached != 0u)
        {
            gLightGridCells[offset + 1u + word] = reached;
            usedWords |= 1u << word;
        }
    }
    gLightGridCells[offset] = usedWords;
}

#endif // LIGHT_GRID_BUILD_HLSLI
