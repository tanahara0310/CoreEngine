#pragma once

#include "Graphics/Terrain/TerrainLayer.h"
#include "Graphics/Terrain/TerrainSurface.h"

#include <cstdint>
#include <filesystem>
#include <vector>

namespace CoreEngine
{
    /// @brief 高さの図を作る設定
    struct TerrainSettings
    {
        int32_t resolution = 1025;    ///< 一辺のサンプル数（2^n + 1）
        float spacing = 1.0f;         ///< サンプルの間隔 [m]
        float minHeight = -20.0f;     ///< 0 に当たる高さ [m]（オブジェクトの位置から）
        float heightRange = 131.07f;  ///< 0 から 65535 までの高さの幅 [m]

        /// @brief 下から順に重ねる層
        std::vector<TerrainLayer> layers = DefaultLayers();

        /// @brief 材質の枠（.terrainmat の綴り。最大 TerrainSurfaceMaps::kMaxMaterials）
        std::vector<std::string> materials;

        /// @brief 上から順に重ねる地表の規則
        std::vector<TerrainSurfaceRule> surfaceRules;

        /// @brief 凹みを測る周りの半径 [m]
        float concavityRadius = 8.0f;

        /// @brief 新しい地形の層（ノイズ 1 枚）
        static std::vector<TerrainLayer> DefaultLayers();

        /// @brief 範囲に収めた設定
        TerrainSettings Clamped() const;

        /// @brief 焼いたデータが今の設定から作ったものかを見分ける値（画像の層は画像の中身も混ぜる）
        uint64_t ComputeHash() const;

        /// @brief 一辺のサンプル数・間隔と、下から layerCount 枚の層だけで決まる値
        uint64_t ComputeLayerPrefixHash(size_t layerCount) const;

        /// @brief 地表の図を焼く元の、材質の枠とそのファイルの中身・規則・凹みの半径で決まる値
        uint64_t ComputeSurfaceHash() const;
    };

    /// @brief 地形の高さの図（正方形・16bit の整数）
    struct TerrainHeightfield
    {
        uint32_t resolution = 0;        ///< 一辺のサンプル数
        float spacing = 1.0f;           ///< サンプルの間隔 [m]
        float minHeight = 0.0f;         ///< 0 に当たる高さ [m]
        float heightRange = 0.0f;       ///< 0 から 65535 までの高さの幅 [m]
        std::vector<uint16_t> heights;  ///< z の行ごとに x の順

        bool IsValid() const
        {
            return resolution >= 2 && heights.size() == static_cast<size_t>(resolution) * resolution;
        }

        /// @brief 一辺の長さ [m]
        float GetSizeMeters() const { return static_cast<float>(resolution - 1) * spacing; }

        /// @brief サンプル (x, z) の高さ [m]（範囲の外は端の値）
        float HeightAt(int32_t x, int32_t z) const;

        /// @brief 地形の中の位置の高さ [m]（サンプルの間は 2 つの三角形で補間する。各マスの対角は (1,0)-(0,1)）
        /// @param localX・localZ 地形の角からの位置 [m]
        float SampleHeight(float localX, float localZ) const;
    };

    /// @brief 焼いた高さの図のファイル（.terraindata。zstd で圧縮）
    namespace TerrainDataFile
    {
        /// @brief 書く（あれば上書き）
        /// @param brushDelta ブラシで盛った分（空なら持たない。持つならサンプルと同じ数）
        /// @param surface 地表の図（nullptr か無効なら持たない。持つなら高さと同じサンプル数）
        bool Write(const std::filesystem::path& path, const TerrainHeightfield& field, uint64_t settingsHash,
                   const std::vector<float>& brushDelta = {}, const TerrainSurfaceMaps* surface = nullptr);

        /// @brief 読む
        /// @param settingsHash 書いたときの設定の値
        /// @param brushDelta ブラシで盛った分（持っていなければ空にする。nullptr なら読まない）
        /// @param surface 地表の図（持っていなければ resolution を 0 にする。nullptr なら読まない）
        bool Read(const std::filesystem::path& path, TerrainHeightfield& field, uint64_t& settingsHash,
                  std::vector<float>* brushDelta = nullptr, TerrainSurfaceMaps* surface = nullptr);
    }
}
