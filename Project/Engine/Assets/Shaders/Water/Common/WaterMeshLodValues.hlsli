// ============================================================
// 水面メッシュの輪の数値（HLSL と C++ の両方から #include する）
// ============================================================
#ifndef WATER_MESH_LOD_VALUES_INCLUDED
#define WATER_MESH_LOD_VALUES_INCLUDED

// 輪の数の上限（輪 k の 1 マスと一辺の長さは岸の格子の 2^k 倍）
#define WATER_MESH_RING_MAX_COUNT 4

// 輪が描かないマスの範囲 [始まり, 終わり)（X・Z とも）
#define WATER_MESH_RING_HOLE_BEGIN_CELL 130
#define WATER_MESH_RING_HOLE_END_CELL 384

// 内側の段の端から内側へ、外側の段の三角形の形から移す幅（外側の段のマスの数）
#define WATER_MESH_RING_BLEND_CELLS 8.0f

// 輪の頂点で波の帯を形に入れる重み（帯のいちばん長い波長を 1 波長あたり MIN 頂点で 0、FULL 頂点で 1）
#define WATER_MESH_RING_GEOMETRY_MIN_VERTICES_PER_WAVE 2.0f
#define WATER_MESH_RING_GEOMETRY_FULL_VERTICES_PER_WAVE 4.0f

#endif // WATER_MESH_LOD_VALUES_INCLUDED
