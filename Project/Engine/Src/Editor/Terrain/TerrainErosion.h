#pragma once

#ifdef CORE_EDITOR

#include "Graphics/Terrain/TerrainLayer.h"

#include <cstdint>
#include <vector>

namespace CoreEngine::TerrainErosion
{
    /// @brief 高さの図を雨粒で浸食する
    /// @details 雨粒を 1 粒ずつ斜面に沿って転がし、速く下る所で周りの土を削って運び、
    ///          緩い所・登りに掛かった所・乾いて運べなくなった所に積もらせる。
    ///          雨粒が届かない幅で区画に分け、離れた区画どうしを並列に回す（結果は並列の数によらず同じ）
    /// @param heights サンプルごとの高さ [m]（z の行ごとに x の順）。結果で上書きする
    /// @param resolution 一辺のサンプル数
    /// @param spacing サンプルの間隔 [m]
    void Run(std::vector<float>& heights, uint32_t resolution, float spacing, const TerrainErosionParams& params);
}

#endif
