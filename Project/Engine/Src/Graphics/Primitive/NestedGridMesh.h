#pragma once

#include "Graphics/Model/ModelData.h"

#include <cstdint>

namespace CoreEngine
{
    /// @brief カメラを囲む入れ子の格子（真ん中の細かい格子と、その外を囲む間隔 2 倍ずつの輪）を作る関数
    /// @details 格子の頂点は原点に置き、animData に (格子の中の u, 格子の中の v, 1, 段) を入れる。
    ///          置く場所は頂点シェーダが段ごとの範囲から決める（Include/Common/NestedGrid.hlsli）
    namespace NestedGridMesh
    {
        /// @brief cells 四方の格子を足す（各マスの対角は (1,0)-(0,1)。PlaneMeshGenerator と同じ並び）
        /// @param level     animData.w に入れる段の番号
        /// @param holeBegin 描かないマスの範囲の始まり（X・Z とも）
        /// @param holeEnd   描かないマスの範囲の終わり（含まない。holeBegin と同じなら全部描く）
        void AppendGrid(ModelData& data, uint32_t cells, float level, uint32_t holeBegin, uint32_t holeEnd);

        /// @brief 輪の範囲の最小の角を、輪の 2 マスの格子に揃えて求める
        /// @param center   範囲の真ん中に置きたい位置 [m]
        /// @param ringSize 輪の一辺の長さ [m]
        /// @param ringCell 輪の 1 マスの幅 [m]
        float SnapRingOrigin(float center, float ringSize, float ringCell);
    }
}
