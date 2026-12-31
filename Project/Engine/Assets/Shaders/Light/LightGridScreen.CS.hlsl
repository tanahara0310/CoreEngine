// ============================================================
// 画面用のライトの格子を作る（画面の升 × 奥行きの段。座標はビュー空間）
// ============================================================

#include "LightGridBuild.hlsli"

/// @brief 升の箱を太らせる割合（格子を引く点の、升の境目での誤差とジッタの分）
static const float kTileMargin = 0.25f;
static const float kSliceMargin = 0.01f;

/// @brief 段の手前の端の奥行き [m]
float SliceNearDepth(uint slice)
{
    if (slice == 0u)
    {
        return 0.0f;
    }
    return exp2((float(slice) - gLightGridBuild.sliceBias) / gLightGridBuild.sliceScale);
}

/// @brief 奥行き viewZ の面で、NDC の点がビュー空間のどこに来るか
float2 ViewPositionAtDepth(float2 ndc, float viewZ)
{
    const float4 p0 = gLightGridBuild.projection0;
    const float4 p1 = gLightGridBuild.projection1;
    const float clipW = viewZ * p1.z + p1.w;
    return (ndc * clipW - viewZ * p0.zw - p1.xy) / p0.xy;
}

LightGridBox GetLightGridBox(uint3 first, uint3 last)
{
    const float2 tileFirst = float2(first.xy) - kTileMargin;
    const float2 tileLast = float2(last.xy) + kTileMargin;
    const float2 ndcA = float2(tileFirst.x * gLightGridBuild.tileToNdc.x - 1.0f, 1.0f - tileFirst.y * gLightGridBuild.tileToNdc.y);
    const float2 ndcB = float2(tileLast.x * gLightGridBuild.tileToNdc.x - 1.0f, 1.0f - tileLast.y * gLightGridBuild.tileToNdc.y);
    const float nearZ = SliceNearDepth(first.z) * (1.0f - kSliceMargin);
    const float farZ = (last.z >= gLightGridBuild.gridSize.z)
        ? gLightGridBuild.farthest : SliceNearDepth(last.z) * (1.0f + kSliceMargin);

    const float2 nearA = ViewPositionAtDepth(ndcA, nearZ);
    const float2 nearB = ViewPositionAtDepth(ndcB, nearZ);
    const float2 farA = ViewPositionAtDepth(ndcA, farZ);
    const float2 farB = ViewPositionAtDepth(ndcB, farZ);
    const float3 boxMin = float3(min(min(nearA, nearB), min(farA, farB)), nearZ);
    const float3 boxMax = float3(max(max(nearA, nearB), max(farA, farB)), farZ);
    LightGridBox box;
    box.center = 0.5f * (boxMin + boxMax);
    box.extent = 0.5f * (boxMax - boxMin);
    return box;
}

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID, uint3 groupId : SV_GroupID, uint groupIndex : SV_GroupIndex)
{
    BuildLightGridCell(cell, groupId, groupIndex);
}
