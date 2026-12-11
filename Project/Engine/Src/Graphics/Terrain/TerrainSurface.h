#pragma once

#include "Math/Vector/Vector3.h"
#include "Utility/JsonManager/JsonManager.h"

#include <cstdint>
#include <string>
#include <vector>

namespace CoreEngine
{
    /// @brief 地形の材質に生やす草の値（.terrainmat の grass）
    struct TerrainGrassSettings
    {
        float density = 0.0f;                       ///< 生える割合（0 で生えない。1 で 12.5cm の格子の点ごとに 1 枚）
        float heightMin = 0.25f;                    ///< 葉の高さの下限 [m]
        float heightMax = 0.55f;                    ///< 葉の高さの上限 [m]
        float width = 0.0175f;                      ///< 葉の根元の幅 [m]
        float bend = 0.35f;                         ///< 葉先の垂れ具合（0 でまっすぐ、1 で横へ寝る）
        float clumpSize = 1.5f;                     ///< 高さと向きを揃える塊の大きさ [m]
        float windStrength = 1.0f;                  ///< 風の効き
        float groundBlend = 0.5f;                   ///< 根元に地面の色を混ぜる割合
        Vector3 baseColor{ 0.16f, 0.24f, 0.06f };   ///< 根元の色（sRGB）
        Vector3 tipColor{ 0.50f, 0.58f, 0.22f };    ///< 先端の色（sRGB）
        float colorVariation = 0.15f;               ///< 塊ごとの色の揺らぎ（0〜1）
        float roughness = 0.75f;                    ///< 粗さ
        float translucency = 0.5f;                  ///< 透け（裏から当たる光が葉を抜けて見える強さ。0〜1）
        float tilt = 0.3f;                          ///< 葉の傾き [rad]（0 でまっすぐ立つ）
        float tiltVariation = 0.25f;                ///< 傾きの葉ごとの揺らぎ [rad]
        float clumpHeight = 0.35f;                  ///< 塊ごとの高さの差（0〜1。塊の高さを ±この割合で変える）
        float clumpPull = 0.2f;                     ///< 葉の根元を塊の中心へ寄せる割合（0〜1）
        float clumpAlign = 0.4f;                    ///< 葉の向きを塊で揃える割合（0〜1）
        float clumpSpread = 0.6f;                   ///< 葉を塊の中心から外へ向ける強さ（0〜1）
        float plumeRatio = 0.0f;                    ///< 穂を付ける葉の割合（0〜1。穂の葉は高く伸び、先が太る）
        Vector3 plumeColor{ 0.86f, 0.80f, 0.64f };  ///< 穂の色（sRGB）

        /// @brief 保存形にする
        json ToJson() const;

        /// @brief 保存形から読む（無いキーは既定の値）
        static TerrainGrassSettings FromJson(const json& value);

        /// @brief 範囲に収めた値
        TerrainGrassSettings Clamped() const;
    };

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
        TerrainGrassSettings grass;          ///< 生やす草

        /// @brief 地表の図に効く値だけの保存形（草の値を除く）
        json ToSurfaceJson() const;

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
        std::vector<uint8_t> grassCut;  ///< 刈った草の量（0 は刈っていない。255 で生えない）
        uint64_t rulesHash = 0;         ///< 焼いたときの規則と材質の値

        bool IsValid() const;

        /// @brief サンプル数を揃え、塗った分を消す
        void Reset(uint32_t sampleResolution);

        /// @brief サンプル数を変える（塗った分と刈った草は近いサンプルから写し、制御と色は Reset と同じにする）
        void Resize(uint32_t sampleResolution);

        /// @brief 刈った草があるか
        bool HasGrassCut() const;

        /// @brief 制御の値を作る（刈った草の量は bit 18〜25）
        static uint32_t PackControl(uint32_t lower, uint32_t upper, float upperWeight, uint8_t grassCut = 0);

        /// @brief 制御の値の刈った草の量を差し替える
        static uint32_t WithGrassCut(uint32_t control, uint8_t grassCut);
    };
}
