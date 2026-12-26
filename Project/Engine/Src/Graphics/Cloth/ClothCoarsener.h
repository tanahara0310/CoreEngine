#pragma once

#include "Math/Vector/Vector3.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace CoreEngine
{
    /// @brief 細かい面から選んだ、粗い布の形
    struct ClothCoarsening {
        std::vector<uint32_t> sources; ///< 粗い点ごとの、元の点の番号
        std::vector<uint32_t> owners;  ///< 元の点ごとの、受け持つ粗い点の番号
        std::vector<std::array<uint32_t, 3>> triangles; ///< 粗い三角形（粗い点の番号。巻き順は元の面と同じ）
        std::vector<float> areas;      ///< 粗い点ごとの、受け持つ面積
        float layerDepth = 0.0f;       ///< 厚みのある形を 1 枚にまとめたとき、省いた裏の面までの深さの最大（厚みが無ければ 0）
    };

    /// @brief 細かい面から、およそ spacing ごとの点を選んで、粗い面を作る
    /// @details 面の縁は、縁の上の点だけで結ぶ。近い所に背中合わせの 2 枚の面があれば、厚みのある 1 枚の布とみなして片方だけを残す。
    /// @param positions 点の位置 [m]（同じ位置の点はまとめてあること）
    /// @param triangles 三角形（つぶれた物と重なった物は除いてあること）
    /// @param isSeam 点ごとの、布でない部分とつながっているか（縁の上で、つながる所とつながらない所の境に点を置く）
    /// @param spacing 粗い点の間隔 [m]（粗すぎて面が残らなければ、残るまで細かくする）
    /// @return 粗い面を作れなければ値なし
    std::optional<ClothCoarsening> CoarsenCloth(std::span<const Vector3> positions,
        std::span<const std::array<uint32_t, 3>> triangles, const std::vector<bool>& isSeam, float spacing);
}
