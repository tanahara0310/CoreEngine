#pragma once

#include "Math/Vector/Vector3.h"
#include "Utility/JsonManager/JsonManager.h"

#include <cstdint>
#include <string>
#include <vector>

namespace CoreEngine
{
    /// @brief 地形の材質（.terrainmat）
    /// @details 画像が 1 枚も無くても、色だけで描ける
    struct TerrainMaterial
    {
        Vector3 color{ 0.5f, 0.5f, 0.5f };   ///< 色（sRGB）。色の画像があれば画像に掛ける
        std::string albedo;                  ///< 色の画像
        std::string normal;                  ///< 法線の画像（DirectX の向き）
        std::string roughnessMap;            ///< 粗さの画像
        std::string occlusion;               ///< AO の画像
        std::string height;                  ///< 高さの画像（境目を高さで混ぜる）
        float tileSize = 4.0f;               ///< 画像 1 枚が覆う長さ [m]
        float normalStrength = 1.0f;         ///< 法線の強さ
        float roughness = 0.9f;              ///< 粗さ（粗さの画像が無いとき）
        float heightBlend = 0.2f;            ///< 境目を高さで混ぜる幅（0 で混ぜ具合のまま）

        /// @brief 保存形にする
        json ToJson() const;

        /// @brief 保存形から読む（無いキーは既定の値）
        static TerrainMaterial FromJson(const json& value);

        /// @brief 範囲に収めた値
        TerrainMaterial Clamped() const;

        /// @brief ファイルから読む（読めなければ false で material は変えない）
        /// @param path `Application/Assets/…` の綴り
        static bool Load(const std::string& path, TerrainMaterial& material);

        /// @brief ファイルへ書く
        bool Save(const std::string& path) const;
    };

    /// @brief 地表の規則の条件 1 つ（範囲の外は、ぼかしの幅で 0 へ落ちる）
    struct TerrainSurfaceRange
    {
        bool enabled = false;
        float min = 0.0f;
        float max = 0.0f;
        float feather = 0.0f;

        /// @brief value が範囲に入っている度合い（0〜1。使わない条件は 1）
        float Evaluate(float value) const;
    };

    /// @brief 地表の規則（材質を塗る条件）
    struct TerrainSurfaceRule
    {
        bool enabled = true;
        std::string name;
        int32_t material = 0;                                          ///< 材質の枠の番号
        float strength = 1.0f;                                         ///< 塗る強さ（0〜1）
        TerrainSurfaceRange slope{ false, 30.0f, 90.0f, 5.0f };        ///< 傾き [度]
        TerrainSurfaceRange height{ false, 0.0f, 100.0f, 5.0f };       ///< 高さ [m]（オブジェクトの位置の Y から）
        TerrainSurfaceRange concavity{ false, 0.5f, 100.0f, 0.5f };    ///< 凹み [m]（周りの平均より低い分。出っ張りは負）
        bool noise = false;                                            ///< まだらにする
        float noiseScale = 30.0f;                                      ///< まだらの模様の大きさ [m]
        float noiseCoverage = 0.5f;                                    ///< まだらで残す割合（0〜1）
        float noiseFeather = 0.1f;                                     ///< まだらの縁のぼかし（0〜1）
        int32_t noiseSeed = 1;                                         ///< まだらの乱数の種

        /// @brief 保存形にする
        json ToJson() const;

        /// @brief 保存形から読む（無いキーは既定の値）
        static TerrainSurfaceRule FromJson(const json& value);

        /// @brief 範囲に収めた値
        TerrainSurfaceRule Clamped() const;
    };

    /// @brief 規則の並びを保存形にする
    json TerrainSurfaceRulesToJson(const std::vector<TerrainSurfaceRule>& rules);

    /// @brief 保存形から規則の並びを読む（配列でなければ false）
    bool TerrainSurfaceRulesFromJson(const json& value, std::vector<TerrainSurfaceRule>& rules);

    /// @brief 地表の図（高さの図と同じサンプル数）
    struct TerrainSurfaceMaps
    {
        /// @brief 材質の枠の数の上限（制御の図の 5bit）
        static constexpr uint32_t kMaxMaterials = 32;

        uint32_t resolution = 0;
        std::vector<uint32_t> control;  ///< 下の材質（bit 0〜4）・上の材質（5〜9）・上の割合（10〜17）
        std::vector<uint32_t> color;    ///< RGBA8（rgb は sRGB の色、a は凹みで暗くする割合の残り）
        std::vector<uint16_t> paint;    ///< 塗った材質（下 8bit は材質の番号 + 1。0 は塗っていない。上 8bit は強さ）
        uint64_t rulesHash = 0;         ///< 焼いたときの規則と材質の値

        bool IsValid() const;

        /// @brief サンプル数を揃え、塗った分を消す
        void Reset(uint32_t sampleResolution);

        /// @brief サンプル数を変える（塗った分は近いサンプルから写し、制御と色は Reset と同じにする）
        void Resize(uint32_t sampleResolution);

        /// @brief 制御の値を作る
        static uint32_t PackControl(uint32_t lower, uint32_t upper, float upperWeight);
    };
}
