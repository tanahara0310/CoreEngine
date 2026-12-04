// ============================================================
// 岸の細かい格子（WaterSurfaceMeshGenerator）
// ------------------------------------------------------------
// 水面のメッシュは、遠くまで覆う粗い格子と、海底の高さを測る範囲に置く岸の細かい格子と、その外を囲む輪。
// 範囲の中は岸の格子が描き、輪と粗い格子は内側の段の範囲の中を描かない。
// 岸の格子の頂点は水面メッシュの範囲の中へ寄せるので、水面メッシュの外の三角形は面積を持たない。
// 岸の格子は範囲の端ほど粗い格子の三角形で補間した形へ寄せ、2 枚の境目で形をつなぐ。
// 利用側: FFTWater.VS / Water.VS / Water.PS / RTWaterSurfaceCommon
// ============================================================
#ifndef WATER_SHORE_MESH_INCLUDED
#define WATER_SHORE_MESH_INCLUDED

#include "WaterMeshLodValues.hlsli"

// 段の番号: 0 = 岸の格子、k = 輪 k（1..kWaterMeshRingMaxCount）、kWaterMeshLevelCoarse = 粗い格子
static const uint kWaterMeshRingMaxCount = WATER_MESH_RING_MAX_COUNT;
static const uint kWaterMeshLevelCoarse = WATER_MESH_RING_MAX_COUNT + 1;
static const uint kWaterMeshRingHoleBeginCell = WATER_MESH_RING_HOLE_BEGIN_CELL;
static const uint kWaterMeshRingHoleEndCell = WATER_MESH_RING_HOLE_END_CELL;
static const float kWaterMeshRingBlendCells = WATER_MESH_RING_BLEND_CELLS;
// 輪の頂点で波の帯を形に入れる重みのしきい値（1 波長あたりの頂点の数。x = 重み 0・y = 重み 1）
static const float2 kWaterMeshRingGeometryVerticesPerWave = float2(
    WATER_MESH_RING_GEOMETRY_MIN_VERTICES_PER_WAVE, WATER_MESH_RING_GEOMETRY_FULL_VERTICES_PER_WAVE);

/// @brief 頂点が岸の格子か輪のものか（WaterSurfaceMeshGenerator が animData.z に 1 を入れる）
bool IsShoreMeshVertex(float4 animData)
{
    return animData.z > 0.5f;
}

/// @brief 岸の格子か輪の頂点の段（WaterSurfaceMeshGenerator が animData.w に入れる。0 = 岸の格子、k = 輪 k）
uint GetShoreMeshVertexLevel(float4 animData)
{
    return (uint)round(animData.w);
}

/// @brief 段 level（0 = 岸の格子、k = 輪 k）の 1 マスと一辺の長さの、岸の格子に対する倍率（2^level）
float GetWaterMeshLevelScale(uint level)
{
    return (float)(1u << level);
}

/// @brief 輪 ring（1..4）の範囲の XZ の最小の角
/// @param originsXZ01 輪 1（xy）と輪 2（zw）の最小の角 [m]
/// @param originsXZ23 輪 3（xy）と輪 4（zw）の最小の角 [m]
float2 SelectWaterMeshRingOrigin(uint ring, float4 originsXZ01, float4 originsXZ23)
{
    if (ring <= 1u)
    {
        return originsXZ01.xy;
    }
    if (ring == 2u)
    {
        return originsXZ01.zw;
    }
    return ring == 3u ? originsXZ23.xy : originsXZ23.zw;
}

/// @brief 段 level（0 = 岸の格子、k = 輪 k）の範囲の XZ の最小の角と一辺の長さ
/// @param shoreOriginXZ 岸の格子の範囲の最小の角 [m]
/// @param shoreSize     岸の格子の範囲の一辺の長さ [m]
void GetWaterMeshLevelWindow(
    uint level, float2 shoreOriginXZ, float shoreSize, float4 ringOriginsXZ01, float4 ringOriginsXZ23,
    out float2 originXZ, out float size)
{
    originXZ = level == 0u ? shoreOriginXZ : SelectWaterMeshRingOrigin(level, ringOriginsXZ01, ringOriginsXZ23);
    size = shoreSize * GetWaterMeshLevelScale(level);
}

/// @brief 輪の頂点の値を、抜いたマスの端から内側へ書き足すマスの数
static const uint kWaterMeshRingHoleWriteMargin = 4u;

/// @brief 輪の頂点 (i, j) が、抜いたマスの端から kWaterMeshRingHoleWriteMargin より奥にあるか
bool IsWaterMeshRingUnusedVertex(uint2 vertexIndex)
{
    return all(vertexIndex > kWaterMeshRingHoleBeginCell + kWaterMeshRingHoleWriteMargin)
        && all(vertexIndex + kWaterMeshRingHoleWriteMargin < kWaterMeshRingHoleEndCell);
}

/// @brief 段 level の画素のうち、内側の段が描くので描かない段の番号（level が岸の格子なら描かない段は無い）
/// @param level     画素の段（0 = 岸の格子、k = 輪 k、kWaterMeshLevelCoarse = 粗い格子）
/// @param ringCount 描く輪の数
/// @return 内側の段の番号（0 = 岸の格子、k = 輪 k）。level が 0 なら kWaterMeshLevelCoarse
uint GetWaterMeshInnerLevel(uint level, uint ringCount)
{
    if (level == 0u)
    {
        return kWaterMeshLevelCoarse;
    }
    return level >= kWaterMeshLevelCoarse ? ringCount : level - 1u;
}

/// @brief 変位前の位置が岸の格子の範囲の中か
/// @param originXZ 範囲の XZ の最小の角 [m]
/// @param size     範囲の一辺の長さ [m]
bool IsInsideShoreMesh(float2 baseXZ, float2 originXZ, float size)
{
    const float2 local = baseXZ - originXZ;
    return all(local >= 0.0f) && all(local <= size);
}

/// @brief 岸の格子の頂点の変位前の位置を、水面メッシュの範囲の中へ寄せる
/// @details 範囲の外の頂点は範囲の端に重なり、その頂点だけでできた三角形は面積を持たない
/// @param surfaceMinXZ 水面メッシュの XZ の最小の角 [m]
/// @param surfaceMaxXZ 水面メッシュの XZ の最大の角 [m]
float2 ClampShoreMeshVertexToSurface(float2 baseXZ, float2 surfaceMinXZ, float2 surfaceMaxXZ)
{
    return clamp(baseXZ, surfaceMinXZ, surfaceMaxXZ);
}

/// @brief 岸の格子の形を、粗い格子の形から岸の格子の形へ移す重み（範囲の端で 0、端から blendWidth より内側で 1）
float ComputeShoreMeshBlend(float2 baseXZ, float2 originXZ, float size, float blendWidth)
{
    const float2 local = baseXZ - originXZ;
    const float2 edge = min(local, size - local);
    return saturate(min(edge.x, edge.y) / max(blendWidth, 1.0e-4f));
}

/// @brief 格子の三角形のうち、点を含むものの 3 頂点と重み
struct WaterGridTriangle
{
    float2 corner0;
    float2 corner1;
    float2 corner2;
    float3 weights;
};

/// @brief 点を含む格子の三角形を返す（各マスの対角は (1,0)-(0,1)。PlaneMeshGenerator と同じ）
/// @param gridOrigin 格子の XZ の最小の角 [m]
/// @param cellSize   1 マスの幅 [m]
WaterGridTriangle FindWaterGridTriangle(float2 xz, float2 gridOrigin, float2 cellSize)
{
    const float2 gridCoord = (xz - gridOrigin) / cellSize;
    const float2 cellIndex = floor(gridCoord);
    const float2 f = gridCoord - cellIndex;
    const float2 cellCorner = gridOrigin + cellIndex * cellSize;

    WaterGridTriangle tri;
    tri.corner1 = cellCorner + float2(cellSize.x, 0.0f);
    tri.corner2 = cellCorner + float2(0.0f, cellSize.y);
    if (f.x + f.y <= 1.0f)
    {
        tri.corner0 = cellCorner;
        tri.weights = float3(1.0f - f.x - f.y, f.x, f.y);
    }
    else
    {
        tri.corner0 = cellCorner + cellSize;
        tri.weights = float3(f.x + f.y - 1.0f, 1.0f - f.y, 1.0f - f.x);
    }
    return tri;
}

#endif // WATER_SHORE_MESH_INCLUDED
