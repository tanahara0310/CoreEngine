#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace CoreEngine
{
    /// @brief 地形のノイズの種類（FastNoiseLite の NoiseType と同じ並び）
    enum class TerrainNoiseType : int32_t { OpenSimplex2, OpenSimplex2S, Cellular, Perlin, ValueCubic, Value };

    /// @brief ノイズの重ね方（FastNoiseLite の FractalType のうち 2D で使うもの）
    enum class TerrainFractalType : int32_t { None, FBm, Ridged, PingPong };

    /// @brief 高さの図を作る設定
    struct TerrainSettings
    {
        int32_t resolution = 1025;    ///< 一辺のサンプル数（2^n + 1）
        float spacing = 1.0f;         ///< サンプルの間隔 [m]
        float minHeight = -20.0f;     ///< 0 に当たる高さ [m]（オブジェクトの位置から）
        float heightRange = 131.07f;  ///< 0 から 65535 までの高さの幅 [m]

        TerrainNoiseType noiseType = TerrainNoiseType::OpenSimplex2;
        TerrainFractalType fractalType = TerrainFractalType::FBm;
        float noiseScale = 300.0f;    ///< ノイズの 1 周期のおよその長さ [m]
        float amplitude = 40.0f;      ///< ノイズの -1〜1 に掛ける高さ [m]
        float baseHeight = 20.0f;     ///< ノイズが 0 の所の高さ [m]
        int32_t octaves = 5;          ///< 重ねる数
        float lacunarity = 2.0f;      ///< 重ねるたびに細かくする倍率
        float gain = 0.5f;            ///< 重ねるたびに弱める倍率
        int32_t seed = 1337;          ///< 乱数の種

        /// @brief 範囲に収めた設定
        TerrainSettings Clamped() const;

        /// @brief 焼いたデータが今の設定から作ったものかを見分ける値
        uint64_t ComputeHash() const;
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
        bool Write(const std::filesystem::path& path, const TerrainHeightfield& field, uint64_t settingsHash);

        /// @brief 読む
        /// @param settingsHash 書いたときの設定の値
        bool Read(const std::filesystem::path& path, TerrainHeightfield& field, uint64_t& settingsHash);
    }
}
