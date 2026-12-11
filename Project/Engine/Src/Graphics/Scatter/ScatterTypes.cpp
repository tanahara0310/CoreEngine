#include "pch.h"
#include "ScatterTypes.h"

#include "Graphics/Asset/AssetRef.h"

#include <algorithm>
#include <cmath>

namespace CoreEngine
{
    namespace
    {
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
        return type;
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
