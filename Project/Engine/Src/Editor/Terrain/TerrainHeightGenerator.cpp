#include "pch.h"
#ifdef CORE_EDITOR
#include "TerrainHeightGenerator.h"

#include "Editor/Terrain/TerrainErosion.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#include "externals/DirectXTex/DirectXTex.h"
#include "externals/FastNoiseLite/FastNoiseLite.h"

#include <algorithm>
#include <cmath>
#include <execution>
#include <numeric>

namespace CoreEngine::TerrainHeightGenerator
{
    namespace
    {
        /// @brief 縁のぼかしの曲線（0〜1）
        float SmoothStep(float edge0, float edge1, float x)
        {
            if (edge1 <= edge0) {
                return x < edge0 ? 0.0f : 1.0f;
            }
            const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        }

        /// @brief 範囲の形の重み（地形の真ん中からの位置 XZ [m]）
        float ShapeWeight(const TerrainLayer& layer, float x, float z)
        {
            const float dx = x - layer.center.x;
            const float dz = z - layer.center.y;
            switch (layer.shape) {
            case TerrainLayerShape::Circle: {
                const float radius = layer.size.x * 0.5f;
                return 1.0f - SmoothStep(radius - layer.feather, radius, std::sqrt(dx * dx + dz * dz));
            }
            case TerrainLayerShape::Rect: {
                const float outside = (std::max)(std::abs(dx) - layer.size.x * 0.5f, std::abs(dz) - layer.size.y * 0.5f);
                return 1.0f - SmoothStep(-layer.feather, 0.0f, outside);
            }
            default:
                return 1.0f;
            }
        }

        float Blend(TerrainBlendMode mode, float current, float value, float weight)
        {
            switch (mode) {
            case TerrainBlendMode::Replace: return current + (value - current) * weight;
            case TerrainBlendMode::Max: return current + ((std::max)(current, value) - current) * weight;
            case TerrainBlendMode::Min: return current + ((std::min)(current, value) - current) * weight;
            default: return current + value * weight;
            }
        }

        /// @brief サンプルの並びと、地形の真ん中からの位置
        struct Grid
        {
            uint32_t resolution = 0;
            float spacing = 1.0f;
            float half = 0.0f;

            float LocalX(uint32_t x) const { return static_cast<float>(x) * spacing - half; }
            float LocalZ(uint32_t z) const { return static_cast<float>(z) * spacing - half; }
        };

        /// @brief 行ごとに並列に、層の値を混ぜる
        /// @param value (x, z, 真ん中からの X, Z, 値) を受けて、値を出せたら true を返す関数
        template <class Value>
        void ApplyRows(const Grid& grid, const TerrainLayer& layer, std::vector<float>& heights, Value&& value)
        {
            std::vector<uint32_t> rows(grid.resolution);
            std::iota(rows.begin(), rows.end(), 0u);
            std::for_each(std::execution::par, rows.begin(), rows.end(), [&](uint32_t z) {
                float* const row = heights.data() + static_cast<size_t>(z) * grid.resolution;
                const float localZ = grid.LocalZ(z);
                for (uint32_t x = 0; x < grid.resolution; ++x) {
                    const float localX = grid.LocalX(x);
                    const float weight = layer.strength * ShapeWeight(layer, localX, localZ);
                    if (weight <= 0.0f) {
                        continue;
                    }
                    float sample = 0.0f;
                    if (!value(x, z, localX, localZ, sample)) {
                        continue;
                    }
                    row[x] = Blend(layer.blend, row[x], sample, weight);
                }
            });
        }

        void ApplyNoise(const Grid& grid, const TerrainLayer& layer, std::vector<float>& heights)
        {
            const TerrainNoiseParams& p = layer.noise;
            FastNoiseLite noise(p.seed);
            noise.SetNoiseType(static_cast<FastNoiseLite::NoiseType>(p.noiseType));
            noise.SetFractalType(static_cast<FastNoiseLite::FractalType>(p.fractalType));
            noise.SetFrequency(1.0f / p.scale);
            noise.SetFractalOctaves(p.octaves);
            noise.SetFractalLacunarity(p.lacunarity);
            noise.SetFractalGain(p.gain);

            const bool warp = p.warpAmplitude > 0.0f;
            FastNoiseLite warper(p.seed + 1);
            warper.SetDomainWarpType(FastNoiseLite::DomainWarpType_OpenSimplex2);
            warper.SetDomainWarpAmp(p.warpAmplitude);
            warper.SetFrequency(1.0f / p.warpScale);

            // ノイズは地形の角から測った位置で読む
            ApplyRows(grid, layer, heights, [&](uint32_t x, uint32_t z, float, float, float& sample) {
                float wx = static_cast<float>(x) * grid.spacing;
                float wz = static_cast<float>(z) * grid.spacing;
                if (warp) {
                    warper.DomainWarp(wx, wz);
                }
                sample = p.baseHeight + noise.GetNoise(wx, wz) * p.amplitude;
                return true;
            });
        }

        /// @brief 画像を 1 チャンネルの 0〜1 にして読む
        bool LoadImageValues(const std::string& path, uint32_t& width, uint32_t& height, std::vector<float>& values)
        {
            if (path.empty()) {
                return false;
            }
            DirectX::ScratchImage loaded;
            if (FAILED(DirectX::LoadFromWICFile(ProjectPaths::Resolve(path).c_str(), DirectX::WIC_FLAGS_IGNORE_SRGB,
                    nullptr, loaded))) {
                Logger::GetInstance().Warnf(LogCategory::System, "Terrain: 高さの画像を読めません: {}", path);
                return false;
            }
            DirectX::ScratchImage converted;
            const DirectX::Image* image = loaded.GetImage(0, 0, 0);
            if (loaded.GetMetadata().format != DXGI_FORMAT_R32_FLOAT) {
                if (FAILED(DirectX::Convert(*image, DXGI_FORMAT_R32_FLOAT, DirectX::TEX_FILTER_DEFAULT,
                        DirectX::TEX_THRESHOLD_DEFAULT, converted))) {
                    Logger::GetInstance().Warnf(LogCategory::System, "Terrain: 高さの画像を変換できません: {}", path);
                    return false;
                }
                image = converted.GetImage(0, 0, 0);
            }
            width = static_cast<uint32_t>(image->width);
            height = static_cast<uint32_t>(image->height);
            values.resize(static_cast<size_t>(width) * height);
            for (uint32_t row = 0; row < height; ++row) {
                const auto* const source = reinterpret_cast<const float*>(image->pixels + row * image->rowPitch);
                std::copy(source, source + width, values.begin() + static_cast<ptrdiff_t>(row) * width);
            }
            return width >= 2 && height >= 2;
        }

        void ApplyImage(const Grid& grid, const TerrainLayer& layer, std::vector<float>& heights)
        {
            uint32_t width = 0;
            uint32_t height = 0;
            std::vector<float> values;
            if (!LoadImageValues(layer.image.path, width, height, values)) {
                return;
            }
            // 画像は範囲（全体なら地形の全部）に引き伸ばす。画像の上が +Z
            const bool whole = layer.shape == TerrainLayerShape::Whole;
            const float minX = whole ? -grid.half : layer.center.x - layer.size.x * 0.5f;
            const float minZ = whole ? -grid.half : layer.center.y - layer.size.y * 0.5f;
            const float extentX = whole ? grid.half * 2.0f : layer.size.x;
            const float extentZ = whole ? grid.half * 2.0f : layer.size.y;
            const TerrainImageParams& p = layer.image;
            ApplyRows(grid, layer, heights, [&](uint32_t, uint32_t, float localX, float localZ, float& sample) {
                const float u = (localX - minX) / extentX;
                const float v = 1.0f - (localZ - minZ) / extentZ;
                if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) {
                    return false;
                }
                const float px = u * static_cast<float>(width - 1);
                const float py = v * static_cast<float>(height - 1);
                const uint32_t x0 = (std::min)(static_cast<uint32_t>(px), width - 2);
                const uint32_t y0 = (std::min)(static_cast<uint32_t>(py), height - 2);
                const float fx = px - static_cast<float>(x0);
                const float fy = py - static_cast<float>(y0);
                const float* const r0 = values.data() + static_cast<size_t>(y0) * width;
                const float* const r1 = r0 + width;
                const float top = r0[x0] + (r0[x0 + 1] - r0[x0]) * fx;
                const float bottom = r1[x0] + (r1[x0 + 1] - r1[x0]) * fx;
                sample = p.heightOffset + (top + (bottom - top) * fy) * p.heightScale;
                return true;
            });
        }

        void ApplyErosion(const Grid& grid, const TerrainLayer& layer, std::vector<float>& heights)
        {
            std::vector<float> eroded = heights;
            TerrainErosion::Run(eroded, grid.resolution, grid.spacing, layer.erosion);
            // 浸食は範囲と強さで、浸食した高さへ寄せる
            std::vector<uint32_t> rows(grid.resolution);
            std::iota(rows.begin(), rows.end(), 0u);
            std::for_each(std::execution::par, rows.begin(), rows.end(), [&](uint32_t z) {
                const size_t offset = static_cast<size_t>(z) * grid.resolution;
                const float localZ = grid.LocalZ(z);
                for (uint32_t x = 0; x < grid.resolution; ++x) {
                    const float weight = layer.strength * ShapeWeight(layer, grid.LocalX(x), localZ);
                    heights[offset + x] += (eroded[offset + x] - heights[offset + x]) * weight;
                }
            });
        }
    }

    const std::vector<float>* Cache::Find(uint64_t key) const
    {
        for (const auto& [entryKey, heights] : entries_) {
            if (entryKey == key) {
                return &heights;
            }
        }
        return nullptr;
    }

    void Cache::Store(uint64_t key, std::vector<float> heights)
    {
        std::erase_if(entries_, [key](const auto& entry) { return entry.first == key; });
        entries_.insert(entries_.begin(), { key, std::move(heights) });
        if (entries_.size() > 2) {
            entries_.resize(2);
        }
    }

    std::optional<std::vector<float>> GenerateHeights(const TerrainSettings& source, const Options& options)
    {
        const TerrainSettings settings = source.Clamped();
        Grid grid;
        grid.resolution = static_cast<uint32_t>(settings.resolution);
        grid.spacing = settings.spacing;
        grid.half = static_cast<float>(grid.resolution - 1) * grid.spacing * 0.5f;

        // 控えてある浸食の結果のうち、いちばん上のものから始める
        std::vector<float> heights;
        size_t first = 0;
        if (options.cache) {
            for (size_t i = settings.layers.size(); i > 0; --i) {
                const TerrainLayer& layer = settings.layers[i - 1];
                if (!layer.enabled || layer.type != TerrainLayerType::Erosion) {
                    continue;
                }
                if (const std::vector<float>* cached = options.cache->Find(settings.ComputeLayerPrefixHash(i))) {
                    heights = *cached;
                    first = i;
                    break;
                }
            }
        }
        if (heights.empty()) {
            heights.assign(static_cast<size_t>(grid.resolution) * grid.resolution, 0.0f);
        }

        for (size_t i = first; i < settings.layers.size(); ++i) {
            const TerrainLayer& layer = settings.layers[i];
            if (!layer.enabled || layer.strength <= 0.0f) {
                continue;
            }
            switch (layer.type) {
            case TerrainLayerType::Noise:
                ApplyNoise(grid, layer, heights);
                break;
            case TerrainLayerType::Image:
                ApplyImage(grid, layer, heights);
                break;
            case TerrainLayerType::Erosion:
                if (!options.allowErosion) {
                    return std::nullopt;
                }
                ApplyErosion(grid, layer, heights);
                if (options.cache) {
                    options.cache->Store(settings.ComputeLayerPrefixHash(i + 1), heights);
                }
                break;
            }
        }
        return heights;
    }

    TerrainHeightfield Quantize(const TerrainSettings& source, const std::vector<float>& heights,
                                const std::vector<float>& brushDelta)
    {
        const TerrainSettings settings = source.Clamped();
        TerrainHeightfield field;
        field.resolution = static_cast<uint32_t>(settings.resolution);
        field.spacing = settings.spacing;
        field.minHeight = settings.minHeight;
        field.heightRange = settings.heightRange;
        const size_t count = static_cast<size_t>(field.resolution) * field.resolution;
        field.heights.resize(count);
        if (heights.size() != count) {
            return field;
        }
        const bool hasDelta = brushDelta.size() == count;
        const float toUnit = 65535.0f / settings.heightRange;
        for (size_t i = 0; i < count; ++i) {
            const float height = heights[i] + (hasDelta ? brushDelta[i] : 0.0f);
            const float unit = std::clamp((height - settings.minHeight) * toUnit, 0.0f, 65535.0f);
            field.heights[i] = static_cast<uint16_t>(std::lround(unit));
        }
        return field;
    }

    std::vector<float> Dequantize(const TerrainHeightfield& field)
    {
        std::vector<float> heights(field.heights.size());
        const float step = field.heightRange / 65535.0f;
        for (size_t i = 0; i < heights.size(); ++i) {
            heights[i] = field.minHeight + static_cast<float>(field.heights[i]) * step;
        }
        return heights;
    }
}

#endif
