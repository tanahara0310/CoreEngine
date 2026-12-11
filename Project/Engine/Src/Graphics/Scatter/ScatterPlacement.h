#pragma once

#include "Graphics/Scatter/ScatterTypes.h"
#include "Math/Vector/Vector3.h"

#include <cstdint>
#include <string>
#include <vector>

namespace CoreEngine
{
    struct TerrainHeightfield;
    struct TerrainSurfaceMaps;

    /// @brief 大量配置を置く地面
    /// @details 高さの図が無ければ、範囲の真ん中の高さの平らな地面として置く
    struct ScatterGround
    {
        Vector3 center{};                              ///< 範囲の真ん中（地形なら地形の中心。高さの規則の基準）
        float size = 100.0f;                           ///< 範囲の一辺 [m]
        const TerrainHeightfield* field = nullptr;     ///< 高さの図（地形の角から size の正方形）
        const TerrainSurfaceMaps* surface = nullptr;   ///< 地表の図（材質の重みの規則に使う）
        float concavityRadius = 8.0f;                  ///< 凹みを測る周りの半径 [m]
    };

    /// @brief 置き方の設定
    struct ScatterPlacementSettings
    {
        float chunkSize = 32.0f;          ///< 区画の一辺 [m]（記録は区画・種類の順に並べる）
        size_t maxInstances = 4'000'000;  ///< 置く数の上限
    };

    /// @brief 種類の規則で地面に置く（同じ入力なら必ず同じ結果になる）
    /// @param variantCounts 種類ごとのモデルの数（0 の種類は置かない）
    /// @param excludedSeeds 手で消した個体の種の番号（置かない）
    /// @param warnings 置けなかった理由（上限など）を足す先
    std::vector<ScatterInstance> PlaceScatter(const std::vector<ScatterType>& types, const std::vector<uint32_t>& variantCounts,
        const ScatterGround& ground, const std::vector<uint32_t>& excludedSeeds, const ScatterPlacementSettings& settings,
        std::vector<std::string>* warnings = nullptr);

    /// @brief 置く結果を決める入力（種類・地面）のハッシュ
    uint64_t ComputeScatterInputHash(const std::vector<ScatterType>& types, const std::vector<uint32_t>& variantCounts,
        const ScatterGround& ground, const ScatterPlacementSettings& settings);
}
