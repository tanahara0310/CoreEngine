// 地形の頂点：入れ子の格子（NestedGridMesh）の頂点を段の範囲に置き、高さの図を読む
#include "TerrainCommon.hlsli"

struct TerrainVertexInput
{
    float4 grid : GRIDCOORD0; // xy = 段の中の位置（0〜1）、z = 1、w = 段
};

TerrainVertexOutput main(TerrainVertexInput input)
{
    const uint level = (uint)round(input.grid.w);
    const float2 origin = GetTerrainLevelOrigin(level);
    const float levelSize = GetTerrainLevelSize(level);
    const float2 terrainMax = gTerrainOriginXZ + gTerrainSizeXZ;

    // 地形の外の頂点は地形の縁へ寄せる（外だけの三角形は面積を持たない）
    const float2 xz = origin + input.grid.xy * levelSize;
    const float2 placedXZ = ClampNestedGridVertex(xz, gTerrainOriginXZ, terrainMax);
    float height = SampleTerrainHeight(placedXZ);

    // 段の端ほど、外側の段の三角形の形へ寄せる（端では外側の段と同じ形になり、継ぎ目が開かない）
    if (level + 1u < gLevelCount)
    {
        const float outerCell = GetTerrainLevelCell(level + 1u);
        const NestedGridTriangle tri = FindNestedGridTriangle(placedXZ, GetTerrainLevelOrigin(level + 1u), outerCell.xx);
        const float outerHeight = dot(tri.weights, float3(
            SampleTerrainHeight(tri.corner0),
            SampleTerrainHeight(tri.corner1),
            SampleTerrainHeight(tri.corner2)));
        const float blend = ComputeNestedGridEdgeBlend(xz, origin, levelSize, gBlendCells * outerCell);
        height = lerp(outerHeight, height, blend);
    }

    const float4 world = float4(placedXZ.x, height, placedXZ.y, 1.0f);

    TerrainVertexOutput output;
    output.position = mul(world, gViewProjection);
    output.worldPosition = world.xyz;
    output.level = level;
    return output;
}
