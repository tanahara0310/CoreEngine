// ============================================================
// 物の映り込み：仕分けで数えた数から、撃つ段と後の段の起動の引数を書く
// ============================================================

#include "../Include/RayTracing/RTReflectionCommon.hlsli"

RWStructuredBuffer<uint> gReflectionRays : register(u0);
RWStructuredBuffer<uint> gReflectionTiles : register(u1);
RWStructuredBuffer<uint> gReflectionCounts : register(u2);
RWStructuredBuffer<uint> gReflectionArguments : register(u3); // [0..2] = 撃つ段 / [3] = 撃つ画素の数 / [4..6] = 後の段

/// @brief グループの数を、横 kReflectionGroupsPerRow の列に折り返して書く
void WriteDispatchArguments(uint offset, uint groupCount)
{
    gReflectionArguments[offset] = min(groupCount, kReflectionGroupsPerRow);
    gReflectionArguments[offset + 1] = (groupCount + kReflectionGroupsPerRow - 1u) / kReflectionGroupsPerRow;
    gReflectionArguments[offset + 2] = 1u;
}

[numthreads(1, 1, 1)]
void main()
{
    const uint rayCount = gReflectionCounts[0];
    const uint tileCount = gReflectionCounts[1];
    gReflectionRays[0] = rayCount;
    gReflectionTiles[0] = tileCount;
    WriteDispatchArguments(0u, (rayCount + kReflectionRaysPerGroup - 1u) / kReflectionRaysPerGroup);
    gReflectionArguments[3] = rayCount;
    WriteDispatchArguments(4u, tileCount);

    // 次のフレームの仕分けは 0 から数える
    gReflectionCounts[0] = 0u;
    gReflectionCounts[1] = 0u;
}
