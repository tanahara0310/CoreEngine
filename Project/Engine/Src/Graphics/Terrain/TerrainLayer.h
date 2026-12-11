#pragma once

#include "Math/Vector/Vector2.h"
#include "Utility/JsonManager/JsonManager.h"

#include <cstdint>
#include <string>
#include <vector>

namespace CoreEngine
{
    /// @brief 地形のノイズの種類（FastNoiseLite の NoiseType と同じ並び）
    enum class TerrainNoiseType : int32_t { OpenSimplex2, OpenSimplex2S, Cellular, Perlin, ValueCubic, Value };

    /// @brief ノイズの重ね方（FastNoiseLite の FractalType のうち 2D で使うもの）
    enum class TerrainFractalType : int32_t { None, FBm, Ridged, PingPong };

    /// @brief 層の種類
    enum class TerrainLayerType : int32_t { Noise, Erosion, Image };

    /// @brief 層の値を下の層の結果へ混ぜる方法
    enum class TerrainBlendMode : int32_t { Add, Replace, Max, Min };

    /// @brief 層を効かせる範囲の形
    enum class TerrainLayerShape : int32_t { Whole, Circle, Rect };

    /// @brief ノイズの層の設定
    struct TerrainNoiseParams
    {
        TerrainNoiseType noiseType = TerrainNoiseType::OpenSimplex2;
        TerrainFractalType fractalType = TerrainFractalType::FBm;
        float scale = 300.0f;         ///< いちばん大きい起伏の 1 周期のおよその長さ [m]
        float amplitude = 40.0f;      ///< ノイズの -1〜1 に掛ける高さ [m]
        float baseHeight = 20.0f;     ///< ノイズが 0 の所の高さ [m]
        int32_t octaves = 5;          ///< 重ねる数
        float lacunarity = 2.0f;      ///< 重ねるたびに細かくする倍率
        float gain = 0.5f;            ///< 重ねるたびに弱める倍率
        int32_t seed = 1337;          ///< 乱数の種
        float warpAmplitude = 0.0f;   ///< 読む位置をずらす量 [m]（0 でずらさない）
        float warpScale = 200.0f;     ///< ずらしの模様の 1 周期のおよその長さ [m]
    };

    /// @brief 浸食の層の設定（雨粒を斜面に沿って転がし、速く下る所で土を削って運び、緩い所や窪みに積もらせる）
    struct TerrainErosionParams
    {
        float droplets = 1.0f;          ///< 1 マスあたりに落とす雨粒の数
        int32_t radius = 3;             ///< 削る半径 [マス]
        int32_t lifetime = 30;          ///< 雨粒が進む歩数（1 歩で 1 マス）
        float inertia = 0.05f;          ///< 前の向きを保つ割合（大きいほど曲がらずに流れる）
        float capacity = 4.0f;          ///< 運べる土の量の倍率
        float erodeSpeed = 0.3f;        ///< 削る速さ
        float depositSpeed = 0.3f;      ///< 積もる速さ
        float evaporateSpeed = 0.01f;   ///< 1 歩ごとに乾く割合
        int32_t seed = 1;               ///< 雨粒を落とす場所の乱数の種
    };

    /// @brief 画像の層の設定（16bit の灰色の PNG を高さとして読む）
    struct TerrainImageParams
    {
        std::string path;                 ///< 画像の綴り（`Application/Assets/…`）
        float heightScale = 100.0f;       ///< 白に当たる高さ [m]
        float heightOffset = 0.0f;        ///< 黒に当たる高さ [m]
    };

    /// @brief 高さの図へ下から順に重ねる層 1 枚
    struct TerrainLayer
    {
        TerrainLayerType type = TerrainLayerType::Noise;
        bool enabled = true;
        std::string name;

        TerrainBlendMode blend = TerrainBlendMode::Add;
        float strength = 1.0f;            ///< 混ぜる強さ（0〜1）

        TerrainLayerShape shape = TerrainLayerShape::Whole;
        Vector2 center{};                 ///< 範囲の中心（地形の真ん中から XZ）[m]
        Vector2 size{ 256.0f, 256.0f };   ///< 範囲の大きさ（円は X を直径に使う）[m]
        float feather = 32.0f;            ///< 範囲の縁をぼかす幅 [m]

        TerrainNoiseParams noise;
        TerrainErosionParams erosion;
        TerrainImageParams image;

        /// @brief 種類の既定の名前
        static const char* DefaultName(TerrainLayerType type);

        /// @brief 種類の既定の値で作る
        static TerrainLayer Make(TerrainLayerType type);

        /// @brief 保存形にする
        json ToJson() const;

        /// @brief 保存形から読む（無いキーは既定の値）
        static TerrainLayer FromJson(const json& value);

        /// @brief 範囲に収めた設定
        TerrainLayer Clamped() const;
    };

    /// @brief 層の並びを保存形にする
    json TerrainLayersToJson(const std::vector<TerrainLayer>& layers);

    /// @brief 保存形から層の並びを読む（配列でなければ false）
    bool TerrainLayersFromJson(const json& value, std::vector<TerrainLayer>& layers);
}
