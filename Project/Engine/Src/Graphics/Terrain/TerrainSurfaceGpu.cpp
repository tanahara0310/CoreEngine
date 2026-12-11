#include "pch.h"
#include "TerrainSurfaceGpu.h"

#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Texture/TextureManager.h"
#include "Math/ColorSpace.h"
#include "Utility/Logger/Logger.h"

#include <algorithm>

namespace CoreEngine
{
    namespace
    {
        /// @brief 画像を読み込み、ヒープの番号を返す（無ければ・読めなければ kNoTexture）
        uint32_t LoadTexture(GraphicsCore& graphics, const std::string& path, TextureColorSpace colorSpace)
        {
            if (path.empty()) {
                return TerrainMaterialGpu::kNoTexture;
            }
            TextureManager& textures = TextureManager::GetInstance();
            if (!textures.IsInitialized()) {
                return TerrainMaterialGpu::kNoTexture;
            }
            const TextureLoadedResource loaded = textures.Load(path, colorSpace);
            if (!loaded.texture || loaded.gpuHandle.ptr == 0) {
                Logger::GetInstance().Warnf(LogCategory::System, "Terrain: 材質の画像を読めません: {}", path);
                return TerrainMaterialGpu::kNoTexture;
            }
            DescriptorAllocator* const descriptors = graphics.GetDescriptorAllocator();
            const uint32_t index = descriptors ? descriptors->GetSRVHeapIndex(loaded.gpuHandle) : UINT32_MAX;
            return index == UINT32_MAX ? TerrainMaterialGpu::kNoTexture : index;
        }
    }

    TerrainMaterialGpu TerrainSurfaceGpu::MakeEntry(GraphicsCore& graphics, const TerrainMaterial& source)
    {
        const TerrainMaterial material = source.Clamped();
        TerrainMaterialGpu entry;
        entry.albedo = LoadTexture(graphics, material.albedo, TextureColorSpace::SRGB);
        entry.normal = LoadTexture(graphics, material.normal, TextureColorSpace::Normal);
        entry.roughness = LoadTexture(graphics, material.roughnessMap, TextureColorSpace::Linear);
        entry.occlusion = LoadTexture(graphics, material.occlusion, TextureColorSpace::Linear);
        entry.height = LoadTexture(graphics, material.height, TextureColorSpace::Linear);
        entry.inverseTileSize = 1.0f / material.tileSize;
        entry.normalStrength = material.normalStrength;
        entry.roughnessValue = material.roughness;
        entry.tint = ColorSpace::SrgbToLinear(material.color);
        entry.heightBlend = material.heightBlend;
        return entry;
    }

    TerrainGrassGpu TerrainSurfaceGpu::MakeGrassEntry(const TerrainMaterial& source)
    {
        const TerrainGrassSettings grass = source.grass.Clamped();
        TerrainGrassGpu entry;
        entry.density = grass.density;
        entry.heightMin = grass.heightMin;
        entry.heightMax = grass.heightMax;
        entry.width = grass.width;
        entry.bend = grass.bend;
        entry.inverseClumpSize = 1.0f / grass.clumpSize;
        entry.windStrength = grass.windStrength;
        entry.groundBlend = grass.groundBlend;
        entry.baseColor = ColorSpace::SrgbToLinear(grass.baseColor);
        entry.colorVariation = grass.colorVariation;
        entry.tipColor = ColorSpace::SrgbToLinear(grass.tipColor);
        entry.roughness = grass.roughness;
        entry.translucency = grass.translucency;
        entry.tilt = grass.tilt;
        entry.tiltVariation = grass.tiltVariation;
        entry.clumpHeight = grass.clumpHeight;
        entry.clumpPull = grass.clumpPull;
        entry.clumpAlign = grass.clumpAlign;
        entry.clumpSpread = grass.clumpSpread;
        entry.plumeRatio = grass.plumeRatio;
        entry.plumeColor = ColorSpace::SrgbToLinear(grass.plumeColor);
        return entry;
    }

    void TerrainSurfaceGpu::LoadMaterials(GraphicsCore& graphics, const std::vector<std::string>& paths)
    {
        const size_t count = (std::min)(paths.size(), static_cast<size_t>(TerrainSurfaceMaps::kMaxMaterials));
        materials_.assign(count, TerrainMaterial{});
        table_.assign(count, TerrainMaterialGpu{});
        grassTable_.assign(count, TerrainGrassGpu{});
        for (size_t i = 0; i < count; ++i) {
            if (!paths[i].empty() && !TerrainMaterial::Load(paths[i], materials_[i])) {
                Logger::GetInstance().Warnf(LogCategory::System, "Terrain: 材質を読めません: {}", paths[i]);
            }
            table_[i] = MakeEntry(graphics, materials_[i]);
            grassTable_[i] = MakeGrassEntry(materials_[i]);
        }
    }

    bool TerrainSurfaceGpu::HasGrass() const
    {
        return std::any_of(grassTable_.begin(), grassTable_.end(), [](const TerrainGrassGpu& grass) { return grass.density > 0.0f; });
    }

    float TerrainSurfaceGpu::GetMaxGrassHeight() const
    {
        float height = 0.0f;
        for (const TerrainGrassGpu& grass : grassTable_) {
            if (grass.density > 0.0f) {
                const float plume = grass.plumeRatio > 0.0f ? kGrassPlumeHeightScale : 1.0f;
                height = (std::max)(height, grass.heightMax * (1.0f + grass.clumpHeight) * plume);
            }
        }
        return height;
    }

    void TerrainSurfaceGpu::SetMaterial(GraphicsCore& graphics, size_t index, const TerrainMaterial& material)
    {
        if (index >= materials_.size()) {
            return;
        }
        materials_[index] = material;
        table_[index] = MakeEntry(graphics, material);
        grassTable_[index] = MakeGrassEntry(material);
    }

    void TerrainSurfaceGpu::UploadMaps(GraphicsCore& graphics, const TerrainSurfaceMaps& maps,
                                       uint32_t x0, uint32_t z0, uint32_t x1, uint32_t z1, const uint32_t* control)
    {
        if (!maps.IsValid()) {
            return;
        }
        const uint32_t* const controlData = control ? control : maps.control.data();
        const uint32_t resolution = maps.resolution;
        const bool controlRecreated = control_.Ensure(graphics, resolution, resolution, DXGI_FORMAT_R32_UINT,
            DXGI_FORMAT_UNKNOWN, sizeof(uint32_t), "TerrainControlMap");
        const bool colorRecreated = color_.Ensure(graphics, resolution, resolution, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
            DXGI_FORMAT_UNKNOWN, sizeof(uint32_t), "TerrainColorMap");
        if (!HasMaps()) {
            return;
        }
        x1 = (std::min)(x1, resolution - 1);
        z1 = (std::min)(z1, resolution - 1);
        if (controlRecreated || colorRecreated || x0 > x1 || z0 > z1) {
            control_.UploadAll(controlData);
            color_.UploadAll(maps.color.data());
            return;
        }
        const size_t rowBytes = static_cast<size_t>(resolution) * sizeof(uint32_t);
        control_.Upload(controlData, rowBytes, x0, z0, x1 - x0 + 1, z1 - z0 + 1);
        color_.Upload(maps.color.data(), rowBytes, x0, z0, x1 - x0 + 1, z1 - z0 + 1);
    }

    void TerrainSurfaceGpu::UploadMaps(GraphicsCore& graphics, const TerrainSurfaceMaps& maps, const uint32_t* control)
    {
        UploadMaps(graphics, maps, 1, 1, 0, 0, control);
    }

    void TerrainSurfaceGpu::Release()
    {
        control_.Release();
        color_.Release();
    }
}
