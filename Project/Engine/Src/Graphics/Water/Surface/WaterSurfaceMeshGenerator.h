#pragma once

#include "Graphics/Primitive/IPrimitiveMeshGenerator.h"

#include <cstdint>
#include <string>

#include "../../../../Assets/Shaders/Water/Common/WaterMeshLodValues.hlsli"

namespace CoreEngine
{
    /// @brief 水面のメッシュ（遠くまで覆う粗い格子と、カメラの周りに置く岸の細かい格子と、その外を囲む輪を 1 本にまとめたもの）
    /// @details 粗い格子は PlaneMeshGenerator と同じ並び（各マスの対角は (1,0)-(0,1)）。
    ///          岸の格子は同じ並びの kShoreSubdivisions 四方の格子で、頂点の位置は原点に置き、
    ///          animData に (格子の中の u, 格子の中の v, 1, 0) を入れる。
    ///          輪 k（1..kMaxRingCount）も同じ並びの kShoreSubdivisions 四方の格子で、内側の段が描くマス
    ///          [kRingHoleBeginCell, kRingHoleEndCell) を抜き、animData に (u, v, 1, k) を入れる。
    ///          置く場所は頂点シェーダ（FFTWater.VS）が毎フレームの範囲（WaterFrameConstants）から決める
    class WaterSurfaceMeshGenerator : public IPrimitiveMeshGenerator {
    public:
        /// @brief 岸の格子と輪の一辺の分割数
        static constexpr uint32_t kShoreSubdivisions = 512;

        /// @brief 輪の数の上限（輪 k の 1 マスと一辺の長さは岸の格子の 2^k 倍）
        static constexpr uint32_t kMaxRingCount = WATER_MESH_RING_MAX_COUNT;

        /// @brief 輪が描かないマスの範囲 [kRingHoleBeginCell, kRingHoleEndCell)（X・Z とも）
        static constexpr uint32_t kRingHoleBeginCell = WATER_MESH_RING_HOLE_BEGIN_CELL;
        static constexpr uint32_t kRingHoleEndCell = WATER_MESH_RING_HOLE_END_CELL;
        static_assert(kRingHoleBeginCell < kRingHoleEndCell && kRingHoleEndCell <= kShoreSubdivisions,
            "輪の抜きは輪の格子の中に収める");

        /// @brief 内側の段の端から内側へ、外側の段の三角形の形から移す幅（外側の段のマスの数）
        static constexpr float kRingBlendCells = WATER_MESH_RING_BLEND_CELLS;

        /// @param size 粗い格子の一辺の長さ（ローカル）
        /// @param subdivisions 粗い格子の一辺の分割数
        /// @param ringCount 岸の格子の外に置く輪の数（kMaxRingCount まで）
        WaterSurfaceMeshGenerator(float size, uint32_t subdivisions, uint32_t ringCount);

        ModelData Generate() const override;
        std::string GetCacheKey() const override;
        const char* GetDisplayName() const override { return "水面"; }

        /// @brief 岸の格子は頂点を原点に置いて頂点シェーダで動かすので、LOD は作らない
        bool UseLod() const override { return false; }

    private:
        float size_ = 1.0f;
        uint32_t subdivisions_ = 1;
        uint32_t ringCount_ = 0;
    };
}
