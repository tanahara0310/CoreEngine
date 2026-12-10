#include "pch.h"
#include "TerrainHeightfield.h"

#include "Utility/Compression/CompressedFile.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace CoreEngine
{
    namespace
    {
        constexpr char kMagic[4] = { 'C', 'E', 'T', 'D' };
        constexpr uint32_t kVersion = 1;

        /// @brief .terraindata の先頭
        struct FileHeader
        {
            char magic[4];
            uint32_t version;
            uint32_t resolution;
            float spacing;
            float minHeight;
            float heightRange;
            uint64_t settingsHash;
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
        s.noiseScale = (std::max)(s.noiseScale, 0.5f);
        s.octaves = std::clamp(s.octaves, 1, 12);
        s.lacunarity = std::clamp(s.lacunarity, 1.0f, 4.0f);
        s.gain = std::clamp(s.gain, 0.0f, 1.0f);
        return s;
    }

    uint64_t TerrainSettings::ComputeHash() const
    {
        const TerrainSettings s = Clamped();
        uint64_t hash = 14695981039346656037ull;
        Mix(hash, kVersion);
        Mix(hash, s.resolution);
        Mix(hash, s.spacing);
        Mix(hash, s.minHeight);
        Mix(hash, s.heightRange);
        Mix(hash, s.noiseType);
        Mix(hash, s.fractalType);
        Mix(hash, s.noiseScale);
        Mix(hash, s.amplitude);
        Mix(hash, s.baseHeight);
        Mix(hash, s.octaves);
        Mix(hash, s.lacunarity);
        Mix(hash, s.gain);
        Mix(hash, s.seed);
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

    bool TerrainDataFile::Write(const std::filesystem::path& path, const TerrainHeightfield& field, uint64_t settingsHash)
    {
        if (!field.IsValid()) {
            return false;
        }
        FileHeader header{};
        std::memcpy(header.magic, kMagic, sizeof(kMagic));
        header.version = kVersion;
        header.resolution = field.resolution;
        header.spacing = field.spacing;
        header.minHeight = field.minHeight;
        header.heightRange = field.heightRange;
        header.settingsHash = settingsHash;

        const size_t heightBytes = field.heights.size() * sizeof(uint16_t);
        std::vector<uint8_t> bytes(sizeof(header) + heightBytes);
        std::memcpy(bytes.data(), &header, sizeof(header));
        std::memcpy(bytes.data() + sizeof(header), field.heights.data(), heightBytes);

        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        return CompressedFile::WriteCompressedData(bytes, path);
    }

    bool TerrainDataFile::Read(const std::filesystem::path& path, TerrainHeightfield& field, uint64_t& settingsHash)
    {
        std::vector<uint8_t> bytes;
        if (!CompressedFile::Read(path, bytes) || bytes.size() < sizeof(FileHeader)) {
            return false;
        }
        FileHeader header{};
        std::memcpy(&header, bytes.data(), sizeof(header));
        if (std::memcmp(header.magic, kMagic, sizeof(kMagic)) != 0 || header.version != kVersion
            || header.resolution < 2 || header.resolution > 8193) {
            return false;
        }
        const size_t count = static_cast<size_t>(header.resolution) * header.resolution;
        if (bytes.size() != sizeof(header) + count * sizeof(uint16_t)) {
            return false;
        }
        field.resolution = header.resolution;
        field.spacing = header.spacing;
        field.minHeight = header.minHeight;
        field.heightRange = header.heightRange;
        field.heights.resize(count);
        std::memcpy(field.heights.data(), bytes.data() + sizeof(header), count * sizeof(uint16_t));
        settingsHash = header.settingsHash;
        return true;
    }
}
