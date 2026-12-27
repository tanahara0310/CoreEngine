#pragma once

#include "Graphics/Model/VertexData.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace CoreEngine
{
    /// @brief 作り直した頂点の数
    struct VertexFrameRepairResult {
        size_t normals = 0;  ///< 法線を作り直した頂点
        size_t tangents = 0; ///< 接線を作り直した頂点
    };

    /// @brief 向きとして使えない法線と接線（0・数でない値・法線と平行な接線）を作り直す
    /// @details 法線は、その頂点を使う三角形の面の向きを、面積で重み付けして足す。
    ///          接線は、その頂点を使う三角形の +u の向きを、面積で重み付けして足し、法線に直交させる。
    ///          三角形から決まらない接線は、法線に直交する適当な向きにする。使える値は変えない。
    /// @param indices 三角形の頂点の番号（3 つで 1 枚）
    VertexFrameRepairResult RepairVertexFrames(std::span<VertexData> vertices, std::span<const int32_t> indices);
}
