// ============================================================
// カメラを囲む入れ子の格子（NestedGridMesh）
// ============================================================
#ifndef NESTED_GRID_INCLUDED
#define NESTED_GRID_INCLUDED

/// @brief 段 level の 1 マスと一辺の長さの、真ん中の格子に対する倍率（2^level）
float GetNestedGridLevelScale(uint level)
{
    return (float)(1u << level);
}

/// @brief 位置が範囲の中か
/// @param originXZ 範囲の XZ の最小の角 [m]
/// @param size     範囲の一辺の長さ [m]
bool IsInsideNestedGridWindow(float2 xz, float2 originXZ, float size)
{
    const float2 local = xz - originXZ;
    return all(local >= 0.0f) && all(local <= size);
}

/// @brief 頂点の位置を矩形の中へ寄せる（矩形の外の頂点だけでできた三角形は面積を持たない）
float2 ClampNestedGridVertex(float2 xz, float2 minXZ, float2 maxXZ)
{
    return clamp(xz, minXZ, maxXZ);
}

/// @brief 範囲の端で 0、端から blendWidth より内側で 1 になる重み
float ComputeNestedGridEdgeBlend(float2 xz, float2 originXZ, float size, float blendWidth)
{
    const float2 local = xz - originXZ;
    const float2 edge = min(local, size - local);
    return saturate(min(edge.x, edge.y) / max(blendWidth, 1.0e-4f));
}

/// @brief 頂点 (i, j) が、抜いたマス [holeBegin, holeEnd) の端から margin より奥にあるか
bool IsNestedGridHoleVertex(uint2 vertexIndex, uint holeBegin, uint holeEnd, uint margin)
{
    return all(vertexIndex > holeBegin + margin) && all(vertexIndex + margin < holeEnd);
}

/// @brief 格子の三角形のうち、点を含むものの 3 頂点と重み
struct NestedGridTriangle
{
    float2 corner0;
    float2 corner1;
    float2 corner2;
    float3 weights;
};

/// @brief 点を含む格子の三角形を返す（各マスの対角は (1,0)-(0,1)。PlaneMeshGenerator と同じ）
/// @param gridOrigin 格子の XZ の最小の角 [m]
/// @param cellSize   1 マスの幅 [m]
NestedGridTriangle FindNestedGridTriangle(float2 xz, float2 gridOrigin, float2 cellSize)
{
    const float2 gridCoord = (xz - gridOrigin) / cellSize;
    const float2 cellIndex = floor(gridCoord);
    const float2 f = gridCoord - cellIndex;
    const float2 cellCorner = gridOrigin + cellIndex * cellSize;

    NestedGridTriangle tri;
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

#endif // NESTED_GRID_INCLUDED
