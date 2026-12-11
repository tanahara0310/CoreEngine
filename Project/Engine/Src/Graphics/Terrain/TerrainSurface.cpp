#include "pch.h"
#include "TerrainSurface.h"

#include "Math/MathCore.h"
#include "Utility/JsonManager/JsonFields.h"

#include <algorithm>
#include <cmath>

namespace CoreEngine
{
    namespace
    {
        constexpr int32_t kMaterialFileVersion = 1;

        constexpr auto kMaterialFields = [](auto& m, auto&& field) {
            field("color", m.color);
            field("albedo", m.albedo);
            field("normal", m.normal);
            field("roughnessMap", m.roughnessMap);
            field("occlusion", m.occlusion);
            field("height", m.height);
            field("tileSize", m.tileSize);
            field("normalStrength", m.normalStrength);
            field("roughness", m.roughness);
            field("heightBlend", m.heightBlend);
        };

        constexpr auto kGrassFields = [](auto& g, auto&& field) {
            field("density", g.density);
            field("heightMin", g.heightMin);
            field("heightMax", g.heightMax);
            field("width", g.width);
            field("bend", g.bend);
            field("clumpSize", g.clumpSize);
            field("windStrength", g.windStrength);
            field("groundBlend", g.groundBlend);
            field("baseColor", g.baseColor);
            field("tipColor", g.tipColor);
            field("colorVariation", g.colorVariation);
            field("roughness", g.roughness);
            field("translucency", g.translucency);
            field("tilt", g.tilt);
            field("tiltVariation", g.tiltVariation);
            field("clumpHeight", g.clumpHeight);
            field("clumpPull", g.clumpPull);
            field("clumpAlign", g.clumpAlign);
            field("clumpSpread", g.clumpSpread);
            field("plumeRatio", g.plumeRatio);
            field("plumeColor", g.plumeColor);
        };

        Vector3 ClampColor(const Vector3& color)
        {
            return Vector3{ std::clamp(color.x, 0.0f, 1.0f), std::clamp(color.y, 0.0f, 1.0f), std::clamp(color.z, 0.0f, 1.0f) };
        }

        constexpr auto kRangeFields = [](auto& r, auto&& field) {
            field("enabled", r.enabled);
            field("min", r.min);
            field("max", r.max);
            field("feather", r.feather);
        };

        constexpr auto kRuleFields = [](auto& r, auto&& field) {
            field("enabled", r.enabled);
            field("name", r.name);
            field("material", r.material);
            field("strength", r.strength);
            field("noise", r.noise);
            field("noiseScale", r.noiseScale);
            field("noiseCoverage", r.noiseCoverage);
            field("noiseFeather", r.noiseFeather);
            field("noiseSeed", r.noiseSeed);
        };

        void ReadRange(const json& node, const char* key, TerrainSurfaceRange& range)
        {
            const auto it = node.find(key);
            if (it != node.end() && it->is_object()) {
                JsonFields::ReadFields(*it, range, kRangeFields);
            }
        }

        TerrainSurfaceRange ClampRange(TerrainSurfaceRange range)
        {
            range.feather = (std::max)(range.feather, 0.0f);
            if (range.max < range.min) {
                std::swap(range.min, range.max);
            }
            return range;
        }
    }

    json TerrainGrassSettings::ToJson() const
    {
        return JsonFields::ToJsonObject(*this, kGrassFields);
    }

    TerrainGrassSettings TerrainGrassSettings::FromJson(const json& value)
    {
        TerrainGrassSettings grass;
        if (value.is_object()) {
            JsonFields::ReadFields(value, grass, kGrassFields);
        }
        return grass;
    }

    TerrainGrassSettings TerrainGrassSettings::Clamped() const
    {
        TerrainGrassSettings g = *this;
        g.density = std::clamp(g.density, 0.0f, 1.0f);
        g.heightMin = std::clamp(g.heightMin, 0.01f, 4.0f);
        g.heightMax = std::clamp(g.heightMax, g.heightMin, 4.0f);
        g.width = std::clamp(g.width, 0.002f, 0.5f);
        g.bend = std::clamp(g.bend, 0.0f, 1.0f);
        g.clumpSize = std::clamp(g.clumpSize, 0.1f, 50.0f);
        g.windStrength = std::clamp(g.windStrength, 0.0f, 4.0f);
        g.groundBlend = std::clamp(g.groundBlend, 0.0f, 1.0f);
        g.baseColor = ClampColor(g.baseColor);
        g.tipColor = ClampColor(g.tipColor);
        g.colorVariation = std::clamp(g.colorVariation, 0.0f, 1.0f);
        g.roughness = std::clamp(g.roughness, 0.0f, 1.0f);
        g.translucency = std::clamp(g.translucency, 0.0f, 1.0f);
        g.tilt = std::clamp(g.tilt, 0.0f, 1.4f);
        g.tiltVariation = std::clamp(g.tiltVariation, 0.0f, 1.0f);
        g.clumpHeight = std::clamp(g.clumpHeight, 0.0f, 1.0f);
        g.clumpPull = std::clamp(g.clumpPull, 0.0f, 1.0f);
        g.clumpAlign = std::clamp(g.clumpAlign, 0.0f, 1.0f);
        g.clumpSpread = std::clamp(g.clumpSpread, 0.0f, 1.0f);
        g.plumeRatio = std::clamp(g.plumeRatio, 0.0f, 1.0f);
        g.plumeColor = ClampColor(g.plumeColor);
        return g;
    }

    json TerrainMaterial::ToSurfaceJson() const
    {
        return JsonFields::ToJsonObject(*this, kMaterialFields);
    }

    json TerrainMaterial::ToJson() const
    {
        json value = ToSurfaceJson();
        value["grass"] = grass.ToJson();
        value["version"] = kMaterialFileVersion;
        return value;
    }

    TerrainMaterial TerrainMaterial::FromJson(const json& value)
    {
        TerrainMaterial material;
        if (value.is_object()) {
            JsonFields::ReadFields(value, material, kMaterialFields);
            const auto grass = value.find("grass");
            if (grass != value.end()) {
                material.grass = TerrainGrassSettings::FromJson(*grass);
            }
        }
        return material;
    }

    TerrainMaterial TerrainMaterial::Clamped() const
    {
        TerrainMaterial m = *this;
        m.color = ClampColor(m.color);
        m.grass = m.grass.Clamped();
        m.tileSize = std::clamp(m.tileSize, 0.05f, 1000.0f);
        m.normalStrength = std::clamp(m.normalStrength, 0.0f, 4.0f);
        m.roughness = std::clamp(m.roughness, 0.0f, 1.0f);
        m.heightBlend = std::clamp(m.heightBlend, 0.0f, 1.0f);
        return m;
    }

    bool TerrainMaterial::Load(const std::string& path, TerrainMaterial& material)
    {
        if (path.empty()) {
            return false;
        }
        const json document = JsonManager::GetInstance().LoadJson(path);
        if (!document.is_object()) {
            return false;
        }
        material = FromJson(document);
        return true;
    }

    bool TerrainMaterial::Save(const std::string& path) const
    {
        return JsonManager::GetInstance().SaveJson(path, ToJson());
    }

    float TerrainSurfaceRange::Evaluate(float value) const
    {
        if (!enabled) {
            return 1.0f;
        }
        const float lower = MathCore::SmoothStep(min - feather, min, value);
        const float upper = 1.0f - MathCore::SmoothStep(max, max + feather, value);
        return lower * upper;
    }

    json TerrainSurfaceRule::ToJson() const
    {
        json value = JsonFields::ToJsonObject(*this, kRuleFields);
        value["slope"] = JsonFields::ToJsonObject(slope, kRangeFields);
        value["height"] = JsonFields::ToJsonObject(height, kRangeFields);
        value["concavity"] = JsonFields::ToJsonObject(concavity, kRangeFields);
        return value;
    }

    TerrainSurfaceRule TerrainSurfaceRule::FromJson(const json& value)
    {
        TerrainSurfaceRule rule;
        if (!value.is_object()) {
            return rule;
        }
        JsonFields::ReadFields(value, rule, kRuleFields);
        ReadRange(value, "slope", rule.slope);
        ReadRange(value, "height", rule.height);
        ReadRange(value, "concavity", rule.concavity);
        return rule;
    }

    TerrainSurfaceRule TerrainSurfaceRule::Clamped() const
    {
        TerrainSurfaceRule r = *this;
        r.material = std::clamp(r.material, 0, static_cast<int32_t>(TerrainSurfaceMaps::kMaxMaterials) - 1);
        r.strength = std::clamp(r.strength, 0.0f, 1.0f);
        r.slope = ClampRange(r.slope);
        r.height = ClampRange(r.height);
        r.concavity = ClampRange(r.concavity);
        r.noiseScale = (std::max)(r.noiseScale, 0.5f);
        r.noiseCoverage = std::clamp(r.noiseCoverage, 0.0f, 1.0f);
        r.noiseFeather = std::clamp(r.noiseFeather, 0.0f, 1.0f);
        return r;
    }

    json TerrainSurfaceRulesToJson(const std::vector<TerrainSurfaceRule>& rules)
    {
        json array = json::array();
        for (const TerrainSurfaceRule& rule : rules) {
            array.push_back(rule.ToJson());
        }
        return array;
    }

    bool TerrainSurfaceRulesFromJson(const json& value, std::vector<TerrainSurfaceRule>& rules)
    {
        if (!value.is_array()) {
            return false;
        }
        rules.clear();
        rules.reserve(value.size());
        for (const json& item : value) {
            rules.push_back(TerrainSurfaceRule::FromJson(item));
        }
        return true;
    }

    bool TerrainSurfaceMaps::IsValid() const
    {
        const size_t count = static_cast<size_t>(resolution) * resolution;
        return resolution >= 2 && control.size() == count && color.size() == count && paint.size() == count
            && grassCut.size() == count;
    }

    void TerrainSurfaceMaps::Reset(uint32_t sampleResolution)
    {
        const size_t count = static_cast<size_t>(sampleResolution) * sampleResolution;
        resolution = sampleResolution;
        control.assign(count, 0u);
        color.assign(count, 0xFF808080u);
        paint.assign(count, 0u);
        grassCut.assign(count, 0u);
        rulesHash = 0;
    }

    void TerrainSurfaceMaps::Resize(uint32_t sampleResolution)
    {
        if (!IsValid() || sampleResolution < 2) {
            Reset(sampleResolution);
            return;
        }
        std::vector<uint16_t> previous = std::move(paint);
        std::vector<uint8_t> previousCut = std::move(grassCut);
        const uint32_t previousResolution = resolution;
        Reset(sampleResolution);
        const float scale = static_cast<float>(previousResolution - 1) / static_cast<float>(sampleResolution - 1);
        for (uint32_t z = 0; z < sampleResolution; ++z) {
            const auto sz = static_cast<uint32_t>(std::lround(static_cast<float>(z) * scale));
            for (uint32_t x = 0; x < sampleResolution; ++x) {
                const auto sx = static_cast<uint32_t>(std::lround(static_cast<float>(x) * scale));
                const size_t target = static_cast<size_t>(z) * sampleResolution + x;
                const size_t source = static_cast<size_t>(sz) * previousResolution + sx;
                paint[target] = previous[source];
                grassCut[target] = previousCut[source];
            }
        }
    }

    bool TerrainSurfaceMaps::HasGrassCut() const
    {
        return std::any_of(grassCut.begin(), grassCut.end(), [](uint8_t value) { return value != 0; });
    }

    uint32_t TerrainSurfaceMaps::PackControl(uint32_t lower, uint32_t upper, float upperWeight, uint8_t grassCut)
    {
        const uint32_t weight = static_cast<uint32_t>(std::lround(std::clamp(upperWeight, 0.0f, 1.0f) * 255.0f));
        return (lower & 31u) | ((upper & 31u) << 5) | (weight << 10) | (static_cast<uint32_t>(grassCut) << 18);
    }

    uint32_t TerrainSurfaceMaps::WithGrassCut(uint32_t control, uint8_t grassCut)
    {
        return (control & ~(255u << 18)) | (static_cast<uint32_t>(grassCut) << 18);
    }
}
