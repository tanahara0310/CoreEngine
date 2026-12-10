#pragma once

#ifdef CORE_EDITOR

#include "Graphics/Terrain/TerrainHeightfield.h"
#include "Math/Vector/Vector3.h"

#include <cstdint>
#include <string>
#include <vector>

namespace CoreEngine::TerrainSurfaceBaker
{
    /// @brief 色の画像の平均の色（リニア。画像が無いか読めなければ白）
    Vector3 ComputeImageAverage(const std::string& path);

    /// @brief 焼くサンプルの範囲（両端を含む。既定は全部）
    struct Rect
    {
        uint32_t x0 = 0;
        uint32_t z0 = 0;
        uint32_t x1 = UINT32_MAX;
        uint32_t z1 = UINT32_MAX;
    };

    /// @brief 高さ・規則・塗った分から、制御の図と色の図を焼く
    /// @details 材質の重みは枠 0 の材質だけから始め、規則を上から順に、塗った分を最後に重ねる。
    ///          重みの大きい 2 つの材質と、その割合を制御の図に書く。
    ///          図のサンプル数が高さと違えば作り直して全部を焼く（塗った分は近いサンプルから写す）
    /// @param averageColors 材質の枠ごとの平均の色（リニア。足りない枠は灰色）
    void Bake(const TerrainHeightfield& field, const TerrainSettings& settings, const std::vector<Vector3>& averageColors,
              TerrainSurfaceMaps& maps, const Rect& rect = {});

    /// @brief 塗るブラシを 1 回当てる（塗った分の図だけを変える）
    /// @param material 材質の枠の番号（TerrainSurfaceMaps::kMaxMaterials 以上なら塗った分を消す）
    /// @param centerX・centerZ 地形の角からの位置 [m]
    /// @param strength 1 回で寄せる割合（0〜1）
    /// @return 変えたサンプルの範囲（何も変えなければ x0 > x1）
    Rect Paint(const TerrainHeightfield& field, TerrainSurfaceMaps& maps, uint32_t material,
               float centerX, float centerZ, float radius, float strength);

    /// @brief 草を刈るブラシを 1 回当てる（刈った草の図と、制御の図の刈った量だけを変える）
    /// @param centerX・centerZ 地形の角からの位置 [m]
    /// @param strength 1 回で寄せる割合（0〜1）
    /// @param restore true なら刈った分を戻す
    /// @return 変えたサンプルの範囲（何も変えなければ x0 > x1）
    Rect CutGrass(const TerrainHeightfield& field, TerrainSurfaceMaps& maps,
                  float centerX, float centerZ, float radius, float strength, bool restore);
}

#endif
