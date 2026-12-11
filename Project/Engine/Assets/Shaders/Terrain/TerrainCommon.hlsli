// ============================================================
// 地形の描画の共通部分（Terrain.VS / Terrain.PS）
// ============================================================
#ifndef TERRAIN_COMMON_INCLUDED
#define TERRAIN_COMMON_INCLUDED

#include "../Include/Common/NestedGrid.hlsli"

cbuffer gTerrain : register(b0)
{
    float4x4 gViewProjection;     // ジッタ込みのビュー射影
    float4x4 gPrevViewProjection; // 前のフレームのビュー射影（動きのベクトル用）
    float4 gLevelOrigins[4];      // 段 2i（xy）と段 2i+1（zw）の範囲の最小の角 [m]
    float2 gTerrainOriginXZ;      // 地形の最小の角 [m]
    float2 gTerrainSizeXZ;        // 地形の大きさ [m]
    float gBaseCellSize;          // 段 0 の 1 マスの幅 [m]
    float gGridCells;             // 段の一辺のマスの数
    uint gLevelCount;             // 描く段の数（段 0 を含む）
    float gBlendCells;            // 段の端から外側の段の形へ寄せる幅（外側の段のマスの数）
    float gHeightBase;            // 高さの図の 0 に当たる世界の Y [m]
    float gHeightScale;           // 高さの図の 1 に当たる高さの幅 [m]
    float gSampleSpacing;         // 高さの図のサンプルの間隔 [m]
    float gSampleCount;           // 高さの図の一辺のサンプル数
    uint gDebugMode;              // 0 = 通常、1 = 段ごとの色
    float3 gCameraPosition;       // カメラの位置 [m]
};

Texture2D<float> gHeightMap : register(t0);

struct TerrainVertexOutput
{
    float4 position : SV_POSITION;
    float3 worldPosition : POSITION0;
    nointerpolation uint level : LEVEL0;
};

/// @brief 段 level の範囲の最小の角 [m]
float2 GetTerrainLevelOrigin(uint level)
{
    const float4 pair = gLevelOrigins[level >> 1];
    return (level & 1u) != 0u ? pair.zw : pair.xy;
}

/// @brief 段 level の 1 マスの幅 [m]
float GetTerrainLevelCell(uint level)
{
    return gBaseCellSize * GetNestedGridLevelScale(level);
}

/// @brief 段 level の範囲の一辺の長さ [m]
float GetTerrainLevelSize(uint level)
{
    return GetTerrainLevelCell(level) * gGridCells;
}

/// @brief 世界の位置 XZ の地形の高さ [m]（範囲の外は端の高さ）
/// @details 1 マスを (1,0)-(0,1) の対角線で 2 つの三角形に分けた面の高さ（区画のモデル・TerrainHeightfield::SampleHeight と同じ）
float SampleTerrainHeight(float2 xz)
{
    const float last = gSampleCount - 1.0f;
    const float2 grid = clamp((xz - gTerrainOriginXZ) / gSampleSpacing, 0.0f, last);
    const float2 cell = min(floor(grid), last - 1.0f);
    const float2 f = grid - cell;
    const int2 p = int2(cell);
    const float h10 = gHeightMap.Load(int3(p + int2(1, 0), 0));
    const float h01 = gHeightMap.Load(int3(p + int2(0, 1), 0));
    float h;
    if (f.x + f.y <= 1.0f)
    {
        const float h00 = gHeightMap.Load(int3(p, 0));
        h = h00 + (h10 - h00) * f.x + (h01 - h00) * f.y;
    }
    else
    {
        const float h11 = gHeightMap.Load(int3(p + int2(1, 1), 0));
        h = h11 + (h01 - h11) * (1.0f - f.x) + (h10 - h11) * (1.0f - f.y);
    }
    return gHeightBase + h * gHeightScale;
}

/// @brief 世界の位置 XZ の地形の法線（高さの図の差から求める）
float3 ComputeTerrainNormal(float2 xz)
{
    const float s = gSampleSpacing;
    const float left = SampleTerrainHeight(xz - float2(s, 0.0f));
    const float right = SampleTerrainHeight(xz + float2(s, 0.0f));
    const float back = SampleTerrainHeight(xz - float2(0.0f, s));
    const float front = SampleTerrainHeight(xz + float2(0.0f, s));
    return normalize(float3(left - right, 2.0f * s, back - front));
}

/// @brief 格子の面の上の点を、視線に沿って高さの図の面（その点で接する平面）まで動かす
/// @param maxShift 動かす長さの上限 [m]
float3 ProjectOntoTerrainSurface(float3 worldPosition, float3 surfaceNormal, float maxShift)
{
    const float3 viewDirection = normalize(worldPosition - gCameraPosition);
    const float facing = dot(viewDirection, surfaceNormal);
    if (facing > -0.02f)
    {
        return worldPosition;
    }
    const float surfaceHeight = SampleTerrainHeight(worldPosition.xz);
    const float shift = (surfaceHeight - worldPosition.y) * surfaceNormal.y / facing;
    return worldPosition + viewDirection * clamp(shift, -maxShift, maxShift);
}

#endif // TERRAIN_COMMON_INCLUDED
