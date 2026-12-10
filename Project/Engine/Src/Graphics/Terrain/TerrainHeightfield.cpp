#include "pch.h"
#include "TerrainHeightfield.h"

#include "Utility/Compression/CompressedFile.h"
#include "Utility/Path/ProjectPaths.h"

#include <DirectXPackedVector.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>

namespace CoreEngine
{
    namespace
    {
        constexpr char kMagic[4] = { 'C', 'E', 'T', 'D' };
        constexpr uint32_t kVersion = 4;

        /// @brief 読める古い版
        constexpr uint32_t kOldestVersion = 2;

        /// @brief 設定の値を混ぜるときの版（ファイルの版を上げても焼き直さない）
        constexpr uint32_t kHashVersion = 2;

        /// @brief FileHeader::flags の印
        constexpr uint32_t kHasBrushDelta = 1u << 0;
        constexpr uint32_t kHasSurface = 1u << 1;
        constexpr uint32_t kHasGrassCut = 1u << 2;

        /// @brief .terraindata の先頭（続けて高さ、印があればブラシで盛った分を半精度で、
        ///        地表の図を「規則の値・制御・色・塗った分」の順で、刈った草を 8bit で）
        struct FileHeader
        {
            char magic[4];
            uint32_t version;
            uint32_t resolution;
            float spacing;
            float minHeight;
            float heightRange;
            uint64_t settingsHash;
            uint32_t flags;
            uint32_t reserved;
        };

        /// @brief FNV-1a で値を混ぜる
        template <class T>
        void Mix(uint64_t& hash, const T& value)
        {
            const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
            for (size_t i = 0; i < sizeof(T); ++i) {
                hash ^= bytes[i];
                hash *= 1099511628211ull;
            }
        }

        void MixBytes(uint64_t& hash, const void* data, size_t size)
        {
            const auto* bytes = static_cast<const uint8_t*>(data);
            for (size_t i = 0; i < size; ++i) {
                hash ^= bytes[i];
                hash *= 1099511628211ull;
            }
        }

        void MixString(uint64_t& hash, const std::string& text)
        {
            Mix(hash, text.size());
            MixBytes(hash, text.data(), text.size());
        }

        /// @brief ファイルの中身を混ぜる（読めなければ大きさ 0 として混ぜる）
        void MixFileContents(uint64_t& hash, const std::string& path)
        {
            std::ifstream file(ProjectPaths::Resolve(path), std::ios::binary);
            if (!file) {
                Mix(hash, size_t{ 0 });
                return;
            }
            const std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            Mix(hash, bytes.size());
            MixBytes(hash, bytes.data(), bytes.size());
        }

        /// @brief 材質のうち地表の図に効く値を混ぜる（草の値は混ぜない。読めなければ大きさ 0 として混ぜる）
        void MixMaterialSurface(uint64_t& hash, const std::string& path)
        {
            TerrainMaterial material;
            if (!TerrainMaterial::Load(path, material)) {
                Mix(hash, size_t{ 0 });
                return;
            }
            MixString(hash, material.ToSurfaceJson().dump());
        }

        void MixLayer(uint64_t& hash, const TerrainLayer& source)
        {
            const TerrainLayer l = source.Clamped();
            Mix(hash, l.type);
            Mix(hash, l.blend);
            Mix(hash, l.strength);
            Mix(hash, l.shape);
            Mix(hash, l.center.x);
            Mix(hash, l.center.y);
            Mix(hash, l.size.x);
            Mix(hash, l.size.y);
            Mix(hash, l.feather);
            switch (l.type) {
            case TerrainLayerType::Noise:
                Mix(hash, l.noise.noiseType);
                Mix(hash, l.noise.fractalType);
                Mix(hash, l.noise.scale);
                Mix(hash, l.noise.amplitude);
                Mix(hash, l.noise.baseHeight);
                Mix(hash, l.noise.octaves);
                Mix(hash, l.noise.lacunarity);
                Mix(hash, l.noise.gain);
                Mix(hash, l.noise.seed);
                Mix(hash, l.noise.warpAmplitude);
                Mix(hash, l.noise.warpScale);
                break;
            case TerrainLayerType::Erosion:
                Mix(hash, l.erosion.droplets);
                Mix(hash, l.erosion.radius);
                Mix(hash, l.erosion.lifetime);
                Mix(hash, l.erosion.inertia);
                Mix(hash, l.erosion.capacity);
                Mix(hash, l.erosion.erodeSpeed);
                Mix(hash, l.erosion.depositSpeed);
                Mix(hash, l.erosion.evaporateSpeed);
                Mix(hash, l.erosion.seed);
                break;
            case TerrainLayerType::Image:
                MixString(hash, l.image.path);
                MixFileContents(hash, l.image.path);
                Mix(hash, l.image.heightScale);
                Mix(hash, l.image.heightOffset);
                break;
            }
        }
    }

    std::vector<TerrainLayer> TerrainSettings::DefaultLayers()
    {
        TerrainLayer layer = TerrainLayer::Make(TerrainLayerType::Noise);
        layer.noise = TerrainNoiseParams{};
        return { layer };
    }

    TerrainSettings TerrainSettings::Clamped() const
    {
        TerrainSettings s = *this;
        // 一辺は 2^n + 1（65〜4097）に寄せる
        int32_t cells = 64;
        while (cells < 4096 && cells + 1 < s.resolution) {
            cells *= 2;
        }
        s.resolution = cells + 1;
        s.spacing = std::clamp(s.spacing, 0.1f, 16.0f);
        s.heightRange = std::clamp(s.heightRange, 1.0f, 4000.0f);
        for (TerrainLayer& layer : s.layers) {
            layer = layer.Clamped();
        }
        if (s.materials.size() > TerrainSurfaceMaps::kMaxMaterials) {
            s.materials.resize(TerrainSurfaceMaps::kMaxMaterials);
        }
        for (TerrainSurfaceRule& rule : s.surfaceRules) {
            rule = rule.Clamped();
        }
        s.concavityRadius = std::clamp(s.concavityRadius, 0.5f, 256.0f);
        return s;
    }

    uint64_t TerrainSettings::ComputeLayerPrefixHash(size_t layerCount) const
    {
        const TerrainSettings s = Clamped();
        uint64_t hash = 14695981039346656037ull;
        Mix(hash, kHashVersion);
        Mix(hash, s.resolution);
        Mix(hash, s.spacing);
        const size_t count = (std::min)(layerCount, s.layers.size());
        for (size_t i = 0; i < count; ++i) {
            if (s.layers[i].enabled) {
                MixLayer(hash, s.layers[i]);
            }
        }
        return hash;
    }

    uint64_t TerrainSettings::ComputeHash() const
    {
        const TerrainSettings s = Clamped();
        uint64_t hash = ComputeLayerPrefixHash(s.layers.size());
        Mix(hash, s.minHeight);
        Mix(hash, s.heightRange);
        return hash;
    }

    uint64_t TerrainSettings::ComputeSurfaceHash() const
    {
        const TerrainSettings s = Clamped();
        uint64_t hash = 14695981039346656037ull;
        Mix(hash, s.materials.size());
        for (const std::string& material : s.materials) {
            MixString(hash, material);
            MixMaterialSurface(hash, material);
        }
        Mix(hash, s.concavityRadius);
        for (const TerrainSurfaceRule& rule : s.surfaceRules) {
            if (!rule.enabled) {
                continue;
            }
            Mix(hash, rule.material);
            Mix(hash, rule.strength);
            for (const TerrainSurfaceRange* range : { &rule.slope, &rule.height, &rule.concavity }) {
                Mix(hash, range->enabled);
                Mix(hash, range->min);
                Mix(hash, range->max);
                Mix(hash, range->feather);
            }
            Mix(hash, rule.noise);
            Mix(hash, rule.noiseScale);
            Mix(hash, rule.noiseCoverage);
            Mix(hash, rule.noiseFeather);
            Mix(hash, rule.noiseSeed);
        }
        return hash;
    }

    float TerrainHeightfield::HeightAt(int32_t x, int32_t z) const
    {
        const int32_t last = static_cast<int32_t>(resolution) - 1;
        x = std::clamp(x, 0, last);
        z = std::clamp(z, 0, last);
        const uint16_t value = heights[static_cast<size_t>(z) * resolution + static_cast<size_t>(x)];
        return minHeight + static_cast<float>(value) * (heightRange / 65535.0f);
    }

    float TerrainHeightfield::SampleHeight(float localX, float localZ) const
    {
        const float last = static_cast<float>(resolution - 1);
        const float gx = std::clamp(localX / spacing, 0.0f, last);
        const float gz = std::clamp(localZ / spacing, 0.0f, last);
        const int32_t x0 = (std::min)(static_cast<int32_t>(gx), static_cast<int32_t>(resolution) - 2);
        const int32_t z0 = (std::min)(static_cast<int32_t>(gz), static_cast<int32_t>(resolution) - 2);
        const float fx = gx - static_cast<float>(x0);
        const float fz = gz - static_cast<float>(z0);
        const float h10 = HeightAt(x0 + 1, z0);
        const float h01 = HeightAt(x0, z0 + 1);
        if (fx + fz <= 1.0f) {
            const float h00 = HeightAt(x0, z0);
            return h00 + (h10 - h00) * fx + (h01 - h00) * fz;
        }
        const float h11 = HeightAt(x0 + 1, z0 + 1);
        return h11 + (h01 - h11) * (1.0f - fx) + (h10 - h11) * (1.0f - fz);
    }

    bool TerrainDataFile::Write(const std::filesystem::path& path, const TerrainHeightfield& field, uint64_t settingsHash,
                                const std::vector<float>& brushDelta, const TerrainSurfaceMaps* surface)
    {
        if (!field.IsValid() || (!brushDelta.empty() && brushDelta.size() != field.heights.size())) {
            return false;
        }
        const bool hasSurface = surface && surface->IsValid() && surface->resolution == field.resolution;
        const bool hasGrassCut = hasSurface && surface->HasGrassCut();
        FileHeader header{};
        std::memcpy(header.magic, kMagic, sizeof(kMagic));
        header.version = kVersion;
        header.resolution = field.resolution;
        header.spacing = field.spacing;
        header.minHeight = field.minHeight;
        header.heightRange = field.heightRange;
        header.settingsHash = settingsHash;
        header.flags = (brushDelta.empty() ? 0u : kHasBrushDelta) | (hasSurface ? kHasSurface : 0u)
            | (hasGrassCut ? kHasGrassCut : 0u);

        const size_t count = field.heights.size();
        const size_t surfaceBytes = (hasSurface ? sizeof(uint64_t) + count * (sizeof(uint32_t) * 2 + sizeof(uint16_t)) : 0)
            + (hasGrassCut ? count : 0);
        std::vector<uint8_t> bytes(sizeof(header) + count * sizeof(uint16_t) + brushDelta.size() * sizeof(uint16_t) + surfaceBytes);
        uint8_t* cursor = bytes.data();
        const auto put = [&cursor](const void* data, size_t size) {
            std::memcpy(cursor, data, size);
            cursor += size;
        };
        put(&header, sizeof(header));
        put(field.heights.data(), count * sizeof(uint16_t));
        for (const float delta : brushDelta) {
            const uint16_t half = DirectX::PackedVector::XMConvertFloatToHalf(delta);
            put(&half, sizeof(half));
        }
        if (hasSurface) {
            put(&surface->rulesHash, sizeof(surface->rulesHash));
            put(surface->control.data(), count * sizeof(uint32_t));
            put(surface->color.data(), count * sizeof(uint32_t));
            put(surface->paint.data(), count * sizeof(uint16_t));
        }
        if (hasGrassCut) {
            put(surface->grassCut.data(), count);
        }

        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        return CompressedFile::WriteCompressedData(bytes, path);
    }

    bool TerrainDataFile::Read(const std::filesystem::path& path, TerrainHeightfield& field, uint64_t& settingsHash,
                               std::vector<float>* brushDelta, TerrainSurfaceMaps* surface)
    {
        std::vector<uint8_t> bytes;
        if (!CompressedFile::Read(path, bytes) || bytes.size() < sizeof(FileHeader)) {
            return false;
        }
        FileHeader header{};
        std::memcpy(&header, bytes.data(), sizeof(header));
        if (std::memcmp(header.magic, kMagic, sizeof(kMagic)) != 0 || header.version < kOldestVersion
            || header.version > kVersion || header.resolution < 2 || header.resolution > 8193) {
            return false;
        }
        const size_t count = static_cast<size_t>(header.resolution) * header.resolution;
        const bool hasDelta = (header.flags & kHasBrushDelta) != 0;
        const bool hasSurface = (header.flags & kHasSurface) != 0;
        const bool hasGrassCut = hasSurface && (header.flags & kHasGrassCut) != 0;
        const size_t expected = sizeof(header) + count * sizeof(uint16_t) * (hasDelta ? 2 : 1)
            + (hasSurface ? sizeof(uint64_t) + count * (sizeof(uint32_t) * 2 + sizeof(uint16_t)) : 0)
            + (hasGrassCut ? count : 0);
        if (bytes.size() != expected) {
            return false;
        }
        const uint8_t* cursor = bytes.data() + sizeof(header);
        const auto take = [&cursor](void* data, size_t size) {
            std::memcpy(data, cursor, size);
            cursor += size;
        };
        field.resolution = header.resolution;
        field.spacing = header.spacing;
        field.minHeight = header.minHeight;
        field.heightRange = header.heightRange;
        field.heights.resize(count);
        take(field.heights.data(), count * sizeof(uint16_t));
        settingsHash = header.settingsHash;

        if (brushDelta) {
            brushDelta->clear();
        }
        if (hasDelta) {
            if (brushDelta) {
                brushDelta->resize(count);
                for (size_t i = 0; i < count; ++i) {
                    uint16_t half = 0;
                    take(&half, sizeof(half));
                    (*brushDelta)[i] = DirectX::PackedVector::XMConvertHalfToFloat(half);
                }
            } else {
                cursor += count * sizeof(uint16_t);
            }
        }

        if (surface) {
            *surface = TerrainSurfaceMaps{};
            if (hasSurface) {
                surface->resolution = header.resolution;
                surface->control.resize(count);
                surface->color.resize(count);
                surface->paint.resize(count);
                take(&surface->rulesHash, sizeof(surface->rulesHash));
                take(surface->control.data(), count * sizeof(uint32_t));
                take(surface->color.data(), count * sizeof(uint32_t));
                take(surface->paint.data(), count * sizeof(uint16_t));
                surface->grassCut.assign(count, 0u);
                if (hasGrassCut) {
                    take(surface->grassCut.data(), count);
                }
            }
        }
        return true;
    }
}
