// 地形の草の増幅：区画の 64 の区切りのうち、描く距離と視錐台に入る物だけを MS へ渡す
#include "TerrainGrass.hlsli"

groupshared GrassPayload sPayload;
groupshared uint sPatchCount;

/// @brief 区切りが描く距離と視錐台に入るか
bool IsGrassPatchVisible(int2 patch)
{
    const float patchSize = gBladeSpacing * kGrassPatchSide;
    const float2 minCorner = GetGrassPatchOrigin(patch);
    const float2 maxCorner = minCorner + patchSize;
    if (any(maxCorner < gTerrainOriginXZ) || any(minCorner > gTerrainOriginXZ + gTerrainSizeXZ))
    {
        return false;
    }

    const float2 centerXZ = minCorner + patchSize * 0.5f;
    const float halfDiagonal = patchSize * 0.7072f;
    if (length(centerXZ - gCameraPosition.xz) - halfDiagonal > gGrassDistance)
    {
        return false;
    }

    // 区切りを、地面の高さから葉の高さまでを包む球で視錐台と比べる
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
    const int2 chunk = gGrassChunks[groupIndex];
    if (threadIndex == 0u)
    {
        sPatchCount = 0u;
        sPayload.chunk = chunk;
    }
    GroupMemoryBarrierWithGroupSync();

    const int2 patch = chunk + int2(threadIndex % kGrassChunkPatchSide, threadIndex / kGrassChunkPatchSide);
    if (IsGrassPatchVisible(patch))
    {
        uint slot;
        InterlockedAdd(sPatchCount, 1u, slot);
        sPayload.patches[slot] = threadIndex;
    }
    GroupMemoryBarrierWithGroupSync();

    DispatchMesh(sPatchCount, 1, 1, sPayload);
}
