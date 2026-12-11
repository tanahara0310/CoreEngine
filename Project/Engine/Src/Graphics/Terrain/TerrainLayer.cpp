#include "pch.h"
#include "TerrainLayer.h"

#include <algorithm>
#include <array>
#include <string_view>
#include <type_traits>

namespace CoreEngine
{
    namespace
    {
        constexpr std::array<std::string_view, 3> kTypeKeys = { "noise", "erosion", "image" };
        constexpr std::array<std::string_view, 4> kBlendKeys = { "add", "replace", "max", "min" };
        constexpr std::array<std::string_view, 3> kShapeKeys = { "whole", "circle", "rect" };

        template <class E, size_t N>
        std::string EnumToKey(E value, const std::array<std::string_view, N>& keys)
        {
            const size_t index = static_cast<size_t>(value);
            return std::string(index < N ? keys[index] : keys[0]);
        }

        template <class E, size_t N>
        E EnumFromKey(const json& node, const char* key, const std::array<std::string_view, N>& keys, E fallback)
        {
            const auto it = node.find(key);
            if (it == node.end() || !it->is_string()) {
                return fallback;
            }
            const std::string& text = it->get_ref<const std::string&>();
            for (size_t i = 0; i < N; ++i) {
                if (keys[i] == text) {
                    return static_cast<E>(i);
                }
            }
            return fallback;
        }

        template <class T>
        void Read(const json& node, const char* key, T& value)
        {
            const auto it = node.find(key);
            if (it == node.end()) {
                return;
            }
            if constexpr (std::is_same_v<T, bool>) {
                if (it->is_boolean()) {
                    value = it->get<bool>();
                }
            } else if constexpr (std::is_same_v<T, std::string>) {
                if (it->is_string()) {
                    value = it->get<std::string>();
                }
            } else if constexpr (std::is_enum_v<T>) {
                if (it->is_number_integer()) {
                    value = static_cast<T>(it->get<int32_t>());
                }
            } else {
                if (it->is_number()) {
                    value = it->get<T>();
                }
            }
        }

        void ReadVector2(const json& node, const char* key, Vector2& value)
        {
            const auto it = node.find(key);
            if (it != node.end() && it->is_array() && it->size() == 2 && (*it)[0].is_number() && (*it)[1].is_number()) {
                value = Vector2{ (*it)[0].get<float>(), (*it)[1].get<float>() };
            }
        }
    }

    const char* TerrainLayer::DefaultName(TerrainLayerType type)
    {
        switch (type) {
        case TerrainLayerType::Erosion: return "浸食";
        case TerrainLayerType::Image: return "画像";
        default: return "ノイズ";
        }
    }

    TerrainLayer TerrainLayer::Make(TerrainLayerType type)
    {
        TerrainLayer layer;
        layer.type = type;
        layer.name = DefaultName(type);
        if (type == TerrainLayerType::Erosion) {
            layer.blend = TerrainBlendMode::Replace;
        } else if (type == TerrainLayerType::Noise) {
            layer.noise.baseHeight = 0.0f;
            layer.noise.amplitude = 10.0f;
            layer.noise.scale = 100.0f;
        }
        return layer;
    }

    json TerrainLayer::ToJson() const
    {
        json value = {
            { "type", EnumToKey(type, kTypeKeys) },
            { "enabled", enabled },
            { "name", name },
            { "blend", EnumToKey(blend, kBlendKeys) },
            { "strength", strength },
            { "shape", EnumToKey(shape, kShapeKeys) },
            { "center", { center.x, center.y } },
            { "size", { size.x, size.y } },
            { "feather", feather },
        };
        switch (type) {
        case TerrainLayerType::Noise:
            value["noise"] = {
                { "noiseType", static_cast<int32_t>(noise.noiseType) },
                { "fractalType", static_cast<int32_t>(noise.fractalType) },
                { "scale", noise.scale },
                { "amplitude", noise.amplitude },
                { "baseHeight", noise.baseHeight },
                { "octaves", noise.octaves },
                { "lacunarity", noise.lacunarity },
                { "gain", noise.gain },
                { "seed", noise.seed },
                { "warpAmplitude", noise.warpAmplitude },
                { "warpScale", noise.warpScale },
            };
            break;
        case TerrainLayerType::Erosion:
            value["erosion"] = {
                { "droplets", erosion.droplets },
                { "radius", erosion.radius },
                { "lifetime", erosion.lifetime },
                { "inertia", erosion.inertia },
                { "capacity", erosion.capacity },
                { "erodeSpeed", erosion.erodeSpeed },
                { "depositSpeed", erosion.depositSpeed },
                { "evaporateSpeed", erosion.evaporateSpeed },
                { "seed", erosion.seed },
            };
            break;
        case TerrainLayerType::Image:
            value["image"] = {
                { "path", image.path },
                { "heightScale", image.heightScale },
                { "heightOffset", image.heightOffset },
            };
            break;
        }
        return value;
    }

    TerrainLayer TerrainLayer::FromJson(const json& value)
    {
        TerrainLayer layer;
        if (!value.is_object()) {
            return layer;
        }
        layer.type = EnumFromKey(value, "type", kTypeKeys, TerrainLayerType::Noise);
        layer = Make(layer.type);
        Read(value, "enabled", layer.enabled);
        Read(value, "name", layer.name);
        layer.blend = EnumFromKey(value, "blend", kBlendKeys, layer.blend);
        Read(value, "strength", layer.strength);
        layer.shape = EnumFromKey(value, "shape", kShapeKeys, layer.shape);
        ReadVector2(value, "center", layer.center);
        ReadVector2(value, "size", layer.size);
        Read(value, "feather", layer.feather);

        if (const auto it = value.find("noise"); it != value.end() && it->is_object()) {
            const json& n = *it;
            Read(n, "noiseType", layer.noise.noiseType);
            Read(n, "fractalType", layer.noise.fractalType);
            Read(n, "scale", layer.noise.scale);
            Read(n, "amplitude", layer.noise.amplitude);
            Read(n, "baseHeight", layer.noise.baseHeight);
            Read(n, "octaves", layer.noise.octaves);
            Read(n, "lacunarity", layer.noise.lacunarity);
            Read(n, "gain", layer.noise.gain);
            Read(n, "seed", layer.noise.seed);
            Read(n, "warpAmplitude", layer.noise.warpAmplitude);
            Read(n, "warpScale", layer.noise.warpScale);
        }
        if (const auto it = value.find("erosion"); it != value.end() && it->is_object()) {
            const json& e = *it;
            Read(e, "droplets", layer.erosion.droplets);
            Read(e, "radius", layer.erosion.radius);
            Read(e, "lifetime", layer.erosion.lifetime);
            Read(e, "inertia", layer.erosion.inertia);
            Read(e, "capacity", layer.erosion.capacity);
            Read(e, "erodeSpeed", layer.erosion.erodeSpeed);
            Read(e, "depositSpeed", layer.erosion.depositSpeed);
            Read(e, "evaporateSpeed", layer.erosion.evaporateSpeed);
            Read(e, "seed", layer.erosion.seed);
        }
        if (const auto it = value.find("image"); it != value.end() && it->is_object()) {
            const json& i = *it;
            Read(i, "path", layer.image.path);
            Read(i, "heightScale", layer.image.heightScale);
            Read(i, "heightOffset", layer.image.heightOffset);
        }
        return layer;
    }

    TerrainLayer TerrainLayer::Clamped() const
    {
        TerrainLayer l = *this;
        l.strength = std::clamp(l.strength, 0.0f, 1.0f);
        l.size.x = (std::max)(l.size.x, 0.1f);
        l.size.y = (std::max)(l.size.y, 0.1f);
        l.feather = (std::max)(l.feather, 0.0f);
        l.noise.scale = (std::max)(l.noise.scale, 0.5f);
        l.noise.octaves = std::clamp(l.noise.octaves, 1, 12);
        l.noise.lacunarity = std::clamp(l.noise.lacunarity, 1.0f, 4.0f);
        l.noise.gain = std::clamp(l.noise.gain, 0.0f, 1.0f);
        l.noise.warpScale = (std::max)(l.noise.warpScale, 0.5f);
        l.erosion.droplets = std::clamp(l.erosion.droplets, 0.0f, 20.0f);
        l.erosion.radius = std::clamp(l.erosion.radius, 1, 8);
        l.erosion.lifetime = std::clamp(l.erosion.lifetime, 1, 100);
        l.erosion.inertia = std::clamp(l.erosion.inertia, 0.0f, 0.99f);
        l.erosion.capacity = std::clamp(l.erosion.capacity, 0.0f, 64.0f);
        l.erosion.erodeSpeed = std::clamp(l.erosion.erodeSpeed, 0.0f, 1.0f);
        l.erosion.depositSpeed = std::clamp(l.erosion.depositSpeed, 0.0f, 1.0f);
        l.erosion.evaporateSpeed = std::clamp(l.erosion.evaporateSpeed, 0.0f, 1.0f);
        return l;
    }

    json TerrainLayersToJson(const std::vector<TerrainLayer>& layers)
    {
        json array = json::array();
        for (const TerrainLayer& layer : layers) {
            array.push_back(layer.ToJson());
        }
        return array;
    }

    bool TerrainLayersFromJson(const json& value, std::vector<TerrainLayer>& layers)
    {
        if (!value.is_array()) {
            return false;
        }
        layers.clear();
        layers.reserve(value.size());
        for (const json& item : value) {
            layers.push_back(TerrainLayer::FromJson(item));
        }
        return true;
    }
}
