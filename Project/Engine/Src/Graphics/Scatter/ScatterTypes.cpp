#include "pch.h"
#include "ScatterTypes.h"

#include "Graphics/Asset/AssetRef.h"
#include "Utility/Compression/CompressedFile.h"
#include "Utility/Logger/Logger.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace CoreEngine
{
    namespace
    {
        json RangeToJson(const TerrainSurfaceRange& range)
        {
            return json{ { "enabled", range.enabled }, { "min", range.min }, { "max", range.max }, { "feather", range.feather } };
        }

        void RangeFromJson(const json& node, const char* key, TerrainSurfaceRange& range)
        {
            const auto it = node.find(key);
            if (it == node.end() || !it->is_object()) {
                return;
            }
            range.enabled = it->value("enabled", range.enabled);
            range.min = it->value("min", range.min);
            range.max = it->value("max", range.max);
            range.feather = it->value("feather", range.feather);
        }

        TerrainSurfaceRange ClampRange(TerrainSurfaceRange range)
        {
            range.feather = (std::max)(range.feather, 0.0f);
            if (range.max < range.min) {
                std::swap(range.min, range.max);
            }
            return range;
        }

        /// @brief `.scatterdata` の頭
        struct DataHeader
        {
            char magic[4] = { 'C', 'E', 'S', 'D' };
            uint32_t version = 1;
            uint64_t inputHash = 0;
            uint32_t instanceCount = 0;
            uint32_t excludedCount = 0;
            uint32_t manualCount = 0;
            uint32_t reserved = 0;
        };
        static_assert(sizeof(DataHeader) == 32);

        constexpr uint32_t kDataVersion = 1;
        constexpr uint32_t kMaxDataCount = 64u * 1024u * 1024u;

        template <class T>
        void AppendBytes(std::vector<uint8_t>& bytes, const T* data, size_t count)
        {
            const size_t size = sizeof(T) * count;
            const size_t offset = bytes.size();
            bytes.resize(offset + size);
            if (size > 0) {
                std::memcpy(bytes.data() + offset, data, size);
            }
        }

        template <class T>
        bool ReadArray(const std::vector<uint8_t>& bytes, size_t& offset, uint32_t count, std::vector<T>& out)
        {
            const size_t size = sizeof(T) * static_cast<size_t>(count);
            if (offset + size > bytes.size()) {
                return false;
            }
            out.resize(count);
            if (size > 0) {
                std::memcpy(out.data(), bytes.data() + offset, size);
            }
            offset += size;
            return true;
        }

        uint32_t PackSnorm16(float value)
        {
            const float clamped = std::clamp(value, -1.0f, 1.0f);
            const int32_t packed = static_cast<int32_t>(std::lround(clamped * 32767.0f));
            return static_cast<uint32_t>(packed) & 0xFFFFu;
        }

        float UnpackSnorm16(uint32_t bits)
        {
            const int16_t value = static_cast<int16_t>(bits & 0xFFFFu);
            return (std::max)(static_cast<float>(value) / 32767.0f, -1.0f);
        }
    }

    void ScatterInstance::SetRotation(float x, float y, float z, float w)
    {
        rotationXY = PackSnorm16(x) | (PackSnorm16(y) << 16);
        rotationZW = PackSnorm16(z) | (PackSnorm16(w) << 16);
    }

    void ScatterInstance::GetRotation(float& x, float& y, float& z, float& w) const
    {
        x = UnpackSnorm16(rotationXY);
        y = UnpackSnorm16(rotationXY >> 16);
        z = UnpackSnorm16(rotationZW);
        w = UnpackSnorm16(rotationZW >> 16);
        const float length = std::sqrt(x * x + y * y + z * z + w * w);
        if (length <= 0.0f) {
            x = y = z = 0.0f;
            w = 1.0f;
            return;
        }
        x /= length;
        y /= length;
        z /= length;
        w /= length;
    }

    Matrix4x4 ScatterInstance::BuildWorldMatrix() const
    {
        float x, y, z, w;
        GetRotation(x, y, z, w);
        const float s = scale;
        Matrix4x4 m{};
        m.m[0][0] = s * (1.0f - 2.0f * (y * y + z * z));
        m.m[0][1] = s * (2.0f * (x * y + w * z));
        m.m[0][2] = s * (2.0f * (x * z - w * y));
        m.m[1][0] = s * (2.0f * (x * y - w * z));
        m.m[1][1] = s * (1.0f - 2.0f * (x * x + z * z));
        m.m[1][2] = s * (2.0f * (y * z + w * x));
        m.m[2][0] = s * (2.0f * (x * z + w * y));
        m.m[2][1] = s * (2.0f * (y * z - w * x));
        m.m[2][2] = s * (1.0f - 2.0f * (x * x + y * y));
        m.m[3][0] = position.x;
        m.m[3][1] = position.y;
        m.m[3][2] = position.z;
        m.m[3][3] = 1.0f;
        return m;
    }

    json ScatterType::ToJson() const
    {
        json modelList = json::array();
        for (const std::string& model : models) {
            modelList.push_back(AssetPathToJson(model));
        }
        return json{
            { "enabled", enabled },
            { "name", name },
            { "models", std::move(modelList) },
            { "density", density },
            { "spacing", spacing },
            { "scaleMin", scaleMin },
            { "scaleMax", scaleMax },
            { "seed", seed },
            { "slope", RangeToJson(slope) },
            { "height", RangeToJson(height) },
            { "concavity", RangeToJson(concavity) },
            { "material", material },
            { "materialWeight", RangeToJson(materialWeight) },
            { "noise", noise },
            { "noiseScale", noiseScale },
            { "noiseCoverage", noiseCoverage },
            { "noiseFeather", noiseFeather },
            { "noiseSeed", noiseSeed },
            { "edgeScale", edgeScale },
            { "alignToSlope", alignToSlope },
            { "tilt", tilt },
            { "sink", sink },
            { "drawDistance", drawDistance },
            { "minScreenSize", minScreenSize },
            { "lod1ScreenSize", lod1ScreenSize },
            { "lod2ScreenSize", lod2ScreenSize },
            { "castShadow", castShadow },
            { "collision", static_cast<int32_t>(collision) },
            { "clearGrassRadius", clearGrassRadius },
        };
    }

    ScatterType ScatterType::FromJson(const json& node)
    {
        ScatterType type;
        if (!node.is_object()) {
            return type;
        }
        type.enabled = node.value("enabled", type.enabled);
        type.name = node.value("name", type.name);
        if (const auto it = node.find("models"); it != node.end() && it->is_array()) {
            for (const json& model : *it) {
                std::string path = JsonToAssetPath(model, "大量配置の種類「" + type.name + "」のモデル");
                if (!path.empty() && type.models.size() < kMaxModels) {
                    type.models.push_back(std::move(path));
                }
            }
        }
        type.density = node.value("density", type.density);
        type.spacing = node.value("spacing", type.spacing);
        type.scaleMin = node.value("scaleMin", type.scaleMin);
        type.scaleMax = node.value("scaleMax", type.scaleMax);
        type.seed = node.value("seed", type.seed);
        RangeFromJson(node, "slope", type.slope);
        RangeFromJson(node, "height", type.height);
        RangeFromJson(node, "concavity", type.concavity);
        type.material = node.value("material", type.material);
        RangeFromJson(node, "materialWeight", type.materialWeight);
        type.noise = node.value("noise", type.noise);
        type.noiseScale = node.value("noiseScale", type.noiseScale);
        type.noiseCoverage = node.value("noiseCoverage", type.noiseCoverage);
        type.noiseFeather = node.value("noiseFeather", type.noiseFeather);
        type.noiseSeed = node.value("noiseSeed", type.noiseSeed);
        type.edgeScale = node.value("edgeScale", type.edgeScale);
        type.alignToSlope = node.value("alignToSlope", type.alignToSlope);
        type.tilt = node.value("tilt", type.tilt);
        type.sink = node.value("sink", type.sink);
        type.drawDistance = node.value("drawDistance", type.drawDistance);
        type.minScreenSize = node.value("minScreenSize", type.minScreenSize);
        type.lod1ScreenSize = node.value("lod1ScreenSize", type.lod1ScreenSize);
        type.lod2ScreenSize = node.value("lod2ScreenSize", type.lod2ScreenSize);
        type.castShadow = node.value("castShadow", type.castShadow);
        type.collision = static_cast<ScatterCollision>(node.value("collision", static_cast<int32_t>(type.collision)));
        type.clearGrassRadius = node.value("clearGrassRadius", type.clearGrassRadius);
        return type.Clamped();
    }

    ScatterType ScatterType::Clamped() const
    {
        ScatterType type = *this;
        if (type.models.size() > kMaxModels) {
            type.models.resize(kMaxModels);
        }
        type.spacing = std::clamp(type.spacing, 0.1f, 1000.0f);
        type.density = std::clamp(type.density, 0.0f, 100.0f / (type.spacing * type.spacing));
        type.scaleMin = std::clamp(type.scaleMin, 0.01f, 100.0f);
        type.scaleMax = std::clamp(type.scaleMax, type.scaleMin, 100.0f);
        type.slope = ClampRange(type.slope);
        type.height = ClampRange(type.height);
        type.concavity = ClampRange(type.concavity);
        type.material = std::clamp(type.material, 0, static_cast<int32_t>(TerrainSurfaceMaps::kMaxMaterials) - 1);
        type.materialWeight = ClampRange(type.materialWeight);
        type.noiseScale = std::clamp(type.noiseScale, 0.1f, 100000.0f);
        type.noiseCoverage = std::clamp(type.noiseCoverage, 0.0f, 1.0f);
        type.noiseFeather = std::clamp(type.noiseFeather, 0.0f, 1.0f);
        type.edgeScale = std::clamp(type.edgeScale, 0.0f, 1.0f);
        type.alignToSlope = std::clamp(type.alignToSlope, 0.0f, 1.0f);
        type.tilt = std::clamp(type.tilt, 0.0f, 90.0f);
        type.sink = std::clamp(type.sink, -100.0f, 100.0f);
        type.drawDistance = std::clamp(type.drawDistance, 0.0f, 100000.0f);
        type.minScreenSize = std::clamp(type.minScreenSize, 0.0f, 100.0f);
        type.lod1ScreenSize = std::clamp(type.lod1ScreenSize, 0.0f, 100.0f);
        type.lod2ScreenSize = std::clamp(type.lod2ScreenSize, 0.0f, type.lod1ScreenSize);
        type.collision = static_cast<ScatterCollision>(std::clamp(static_cast<int32_t>(type.collision),
            static_cast<int32_t>(ScatterCollision::None), static_cast<int32_t>(ScatterCollision::Mesh)));
        type.clearGrassRadius = std::clamp(type.clearGrassRadius, 0.0f, 100.0f);
        return type;
    }

    namespace ScatterDataFile
    {
        bool Write(const std::filesystem::path& path, const ScatterData& data)
        {
            DataHeader header;
            header.version = kDataVersion;
            header.inputHash = data.inputHash;
            header.instanceCount = static_cast<uint32_t>(data.instances.size());
            header.excludedCount = static_cast<uint32_t>(data.excludedSeeds.size());
            header.manualCount = static_cast<uint32_t>(data.manual.size());
            std::vector<uint8_t> bytes;
            bytes.reserve(sizeof(DataHeader) + data.instances.size() * sizeof(ScatterInstance)
                + data.excludedSeeds.size() * sizeof(uint32_t) + data.manual.size() * sizeof(ScatterInstance));
            AppendBytes(bytes, &header, 1);
            AppendBytes(bytes, data.instances.data(), data.instances.size());
            AppendBytes(bytes, data.excludedSeeds.data(), data.excludedSeeds.size());
            AppendBytes(bytes, data.manual.data(), data.manual.size());
            std::error_code error;
            std::filesystem::create_directories(path.parent_path(), error);
            if (!CompressedFile::WriteCompressedData(bytes, path)) {
                Logger::GetInstance().Warnf(LogCategory::System, "Scatter: 配置の記録を書けません: {}", path.string());
                return false;
            }
            return true;
        }

        bool Read(const std::filesystem::path& path, ScatterData& data)
        {
            std::vector<uint8_t> bytes;
            if (!CompressedFile::Read(path, bytes) || bytes.size() < sizeof(DataHeader)) {
                return false;
            }
            DataHeader header;
            std::memcpy(&header, bytes.data(), sizeof(DataHeader));
            if (std::memcmp(header.magic, "CESD", 4) != 0 || header.version != kDataVersion
                || header.instanceCount > kMaxDataCount || header.excludedCount > kMaxDataCount || header.manualCount > kMaxDataCount) {
                Logger::GetInstance().Warnf(LogCategory::System, "Scatter: 配置の記録の形が違います: {}", path.string());
                return false;
            }
            ScatterData loaded;
            loaded.inputHash = header.inputHash;
            size_t offset = sizeof(DataHeader);
            if (!ReadArray(bytes, offset, header.instanceCount, loaded.instances)
                || !ReadArray(bytes, offset, header.excludedCount, loaded.excludedSeeds)
                || !ReadArray(bytes, offset, header.manualCount, loaded.manual)
                || offset != bytes.size()) {
                Logger::GetInstance().Warnf(LogCategory::System, "Scatter: 配置の記録の大きさが合いません: {}", path.string());
                return false;
            }
            data = std::move(loaded);
            return true;
        }
    }

    uint32_t ScatterHash(uint32_t value)
    {
        value ^= value >> 16;
        value *= 0x7feb352du;
        value ^= value >> 15;
        value *= 0x846ca68bu;
        value ^= value >> 16;
        return value;
    }

    uint32_t ScatterHash(uint32_t a, uint32_t b)
    {
        return ScatterHash(a ^ (ScatterHash(b) + 0x9e3779b9u + (a << 6) + (a >> 2)));
    }

    float ScatterHashToUnit(uint32_t hash)
    {
        return static_cast<float>(hash >> 8) * (1.0f / 16777216.0f);
    }
}
