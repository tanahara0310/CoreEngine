// ============================================================
// まわり用のライトの格子を作る（カメラを囲む立方体を、外側ほど粗く重ねた物。座標はカメラからの差）
// ============================================================

#include "LightGridBuild.hlsli"

/// @brief 升の箱を太らせる割合（格子を引く点の、升の境目での誤差の分）
static const float kCellMargin = 0.01f;

LightGridBox GetLightGridBox(uint3 first, uint3 last)
{
    const uint level = first.z / kWorldLightGridSize;
    const float cellSize = kWorldLightGridCellSize * float(1u << level);
    const float3 origin = float3(0.0f, 0.0f, float(level * kWorldLightGridSize)) + float(kWorldLightGridSize / 2u);
    const float3 boxMin = (float3(first) - origin - kCellMargin) * cellSize;
    const float3 boxMax = (float3(last) - origin + kCellMargin) * cellSize;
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
