// 地形の草の増幅：区画の 64 の区切りのうち、その段の距離の輪と視錐台に入る物だけを MS へ渡す
#include "TerrainGrass.hlsli"

groupshared GrassPayload sPayload;
groupshared uint sPatchCount;

/// @brief 区切りがその段の距離の輪と視錐台に入るか
bool IsGrassPatchVisible(int2 patch, uint level)
{
    // 葉は区切りの外へ少しずれるので、その分だけ広げて比べる
    const float margin = GetGrassJitterMargin();
    const float patchSize = GetGrassLevelSpacing(level) * kGrassPatchSide;
    const float2 minCorner = GetGrassPatchOrigin(patch, level) - margin;
    const float2 maxCorner = minCorner + patchSize + margin * 2.0f;
    if (any(maxCorner < gTerrainOriginXZ) || any(minCorner > gTerrainOriginXZ + gTerrainSizeXZ))
    {
        return false;
    }

    const float2 camera = gCameraPosition.xz;
    const float nearest = length(clamp(camera, minCorner, maxCorner) - camera);
    const float farthest = length(max(abs(minCorner - camera), abs(maxCorner - camera)));
    if (nearest > gGrassLevelDistances[level] || farthest < GetGrassLevelInner(level))
    {
        return false;
    }

    // 区切りを、地面の高さから葉の高さまでを包む球で視錐台と比べる
    const float2 centerXZ = (minCorner + maxCorner) * 0.5f;
    const float halfDiagonal = (maxCorner.x - minCorner.x) * 0.7072f;
    const float3 center = float3(centerXZ.x, SampleTerrainHeight(centerXZ) + gMaxBladeHeight * 0.5f, centerXZ.y);
    const float radius = halfDiagonal * 1.5f + gMaxBladeHeight * 0.5f;
    [unroll]
    for (uint i = 0; i < 6; ++i)
    {
        if (dot(gFrustumPlanes[i].xyz, center) + gFrustumPlanes[i].w < -radius)
        {
            return false;
        }
    }
    return true;
}

[numthreads(kGrassPatchesPerChunk, 1, 1)]
void main(uint threadIndex : SV_GroupThreadID, uint groupIndex : SV_GroupID)
{
    const GrassChunk chunk = gGrassChunks[groupIndex];
    if (threadIndex == 0u)
    {
        sPatchCount = 0u;
        sPayload.chunk = chunk.corner;
        sPayload.level = chunk.level;
    }
    GroupMemoryBarrierWithGroupSync();

    const int2 patch = chunk.corner + int2(threadIndex % kGrassChunkPatchSide, threadIndex / kGrassChunkPatchSide);
    if (IsGrassPatchVisible(patch, chunk.level))
    {
        uint slot;
        InterlockedAdd(sPatchCount, 1u, slot);
        sPayload.patches[slot] = threadIndex;
    }
    GroupMemoryBarrierWithGroupSync();

    DispatchMesh(sPatchCount, 1, 1, sPayload);
}
