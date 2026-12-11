#pragma once

#include "Graphics/Terrain/TerrainSurface.h"
#include "Graphics/Texture/Runtime/CpuWritableTexture2D.h"
#include "Math/Vector/Vector3.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace CoreEngine
{
    class GraphicsCore;

    /// @brief 地形の材質 1 つ分の GPU の値（TerrainSurface.hlsli の TerrainMaterialGpu と同じ並び）
    struct TerrainMaterialGpu
    {
        /// @brief 画像が無い印
        static constexpr uint32_t kNoTexture = UINT32_MAX;

        uint32_t albedo = kNoTexture;      ///< 色の画像（ヒープの番号）
        uint32_t normal = kNoTexture;      ///< 法線の画像
        uint32_t roughness = kNoTexture;   ///< 粗さの画像
        uint32_t occlusion = kNoTexture;   ///< AO の画像
        uint32_t height = kNoTexture;      ///< 高さの画像
        float inverseTileSize = 0.25f;     ///< 1 / 画像 1 枚が覆う長さ [1/m]
        float normalStrength = 1.0f;
        float roughnessValue = 0.9f;
        Vector3 tint{ 1.0f, 1.0f, 1.0f };  ///< 色（リニア）
        float heightBlend = 0.2f;
    };
    static_assert(sizeof(TerrainMaterialGpu) == 48, "TerrainMaterialGpu は 48 バイト");

    /// @brief 材質 1 つ分の草の GPU の値（TerrainGrass.hlsli の TerrainGrassGpu と同じ並び）
    struct TerrainGrassGpu
    {
        float density = 0.0f;
        float heightMin = 0.25f;
        float heightMax = 0.55f;
        float width = 0.0175f;
        float bend = 0.35f;
        float inverseClumpSize = 1.0f / 1.5f;  ///< 1 / 塊の大きさ [1/m]
        float windStrength = 1.0f;
        float groundBlend = 0.5f;
        Vector3 baseColor{};                   ///< 根元の色（リニア）
        float colorVariation = 0.15f;
        Vector3 tipColor{};                    ///< 先端の色（リニア）
        float roughness = 0.75f;
        float translucency = 0.5f;
        float tilt = 0.3f;                     ///< 傾き [rad]
        float tiltVariation = 0.25f;           ///< 傾きの揺らぎ [rad]
        float clumpHeight = 0.35f;
        float clumpPull = 0.2f;
        float clumpAlign = 0.4f;
        float clumpSpread = 0.6f;
        float plumeRatio = 0.0f;
        Vector3 plumeColor{};                  ///< 穂の色（リニア）
        float padding = 0.0f;
    };
    static_assert(sizeof(TerrainGrassGpu) == 112, "TerrainGrassGpu は 112 バイト");

    /// @brief 穂を付けた葉の高さの倍率（TerrainGrass.hlsli の kGrassPlumeHeightScale と同じ）
    inline constexpr float kGrassPlumeHeightScale = 1.45f;

    /// @brief 地形の地表を描くための GPU の値（材質の表・画像・制御の図・色の図）
    class TerrainSurfaceGpu {
    public:
        TerrainSurfaceGpu() = default;
        TerrainSurfaceGpu(const TerrainSurfaceGpu&) = delete;
        TerrainSurfaceGpu& operator=(const TerrainSurfaceGpu&) = delete;

        /// @brief 材質のファイルを読み、画像を読み込んで材質の表を作る
        /// @details 読めない材質の枠は灰色の材質にする
        void LoadMaterials(GraphicsCore& graphics, const std::vector<std::string>& paths);

        /// @brief 材質の中身を差し替える（画像は読み込み直す）
        void SetMaterial(GraphicsCore& graphics, size_t index, const TerrainMaterial& material);

        /// @brief 地表の図の矩形を GPU へ写す（大きさが変わったら全部）
        /// @param control 制御の値を差し替える並び（maps.control と同じ大きさ。nullptr なら maps.control）
        void UploadMaps(GraphicsCore& graphics, const TerrainSurfaceMaps& maps, uint32_t x0, uint32_t z0, uint32_t x1, uint32_t z1,
            const uint32_t* control = nullptr);

        /// @brief 地表の図の全部を GPU へ写す
        void UploadMaps(GraphicsCore& graphics, const TerrainSurfaceMaps& maps, const uint32_t* control = nullptr);

        /// @brief 制御の図と色の図を放す
        void Release();

        bool HasMaps() const { return control_.IsValid() && color_.IsValid(); }
        const std::vector<TerrainMaterial>& GetMaterials() const { return materials_; }
        std::span<const TerrainMaterialGpu> GetTable() const { return table_; }
        /// @brief 材質ごとの草の値（材質の表と同じ並び）
        std::span<const TerrainGrassGpu> GetGrassTable() const { return grassTable_; }
        /// @brief 草が生える材質があるか
        bool HasGrass() const;
        /// @brief 草が生える材質のうち、いちばん高い葉の高さ [m]
        float GetMaxGrassHeight() const;
        const CpuWritableTexture2D& GetControlMap() const { return control_; }
        const CpuWritableTexture2D& GetColorMap() const { return color_; }

    private:
        static TerrainMaterialGpu MakeEntry(GraphicsCore& graphics, const TerrainMaterial& material);
        static TerrainGrassGpu MakeGrassEntry(const TerrainMaterial& material);

        std::vector<TerrainMaterial> materials_;
        std::vector<TerrainMaterialGpu> table_;
        std::vector<TerrainGrassGpu> grassTable_;
        CpuWritableTexture2D control_;
        CpuWritableTexture2D color_;
    };
}
