#include "pch.h"
#include "LightChangeTracker.h"

#include <algorithm>
#include <cmath>

#include "Graphics/Light/LightManager.h"
#include "Graphics/Light/LightPhotometry.h"
#include "Math/MathCore.h"

namespace CoreEngine
{
    namespace
    {
        /// @brief 3 成分のうち大きいもの
        float MaxComponent(const Vector3& v)
        {
            return (std::max)({ v.x, v.y, v.z });
        }

        /// @brief 向きの変化の cos が閾値より小さいか（長さ 0 の向きは比べない）
        bool DirectionDiffers(const Vector3& a, const Vector3& b, float cosAngle)
        {
            const float lengthA = Length(a);
            const float lengthB = Length(b);
            if (lengthA <= 1e-6f || lengthB <= 1e-6f) {
                return false;
            }
            return Dot(a, b) / (lengthA * lengthB) < cosAngle;
        }
    }

    bool LightChangeTracker::Update(const LightManager& lights, std::span<const EmissiveSource> emissives,
        const Thresholds& thresholds)
    {
        current_.clear();
        const uint32_t directionalCount = lights.GetLightCount(LightType::Directional);
        for (uint32_t i = 0; i < directionalCount; ++i) {
            const Light* light = lights.GetDirectionalLight(i);
            if (!light) {
                continue;
            }
            Entry entry;
            entry.type = LightType::Directional;
            entry.enabled = light->enabled;
            entry.direction = light->direction;
            entry.radiance = LightPhotometry::TintedColor(*light) * light->intensity;
            current_.push_back(entry);
        }
        lights.ForEachLocalLight([this, &lights](LightHandle handle, const Light& light) {
            Entry entry;
            entry.type = light.type;
            entry.handle = handle;
            entry.enabled = light.enabled;
            entry.position = light.position;
            entry.direction = light.direction;
            entry.radiance = LightPhotometry::TintedColor(light) * lights.GetStandardIntensity(light);
            entry.range = light.range;
            current_.push_back(entry);
        });

        // 光る物は id の順に並べて、出どころの並びが変わっても同じ物どうしを比べる
        const size_t firstEmissive = current_.size();
        for (const EmissiveSource& source : emissives) {
            Entry entry;
            entry.emissive = true;
            entry.id = source.id;
            entry.enabled = true;
            entry.position = source.center;
            entry.radiance = source.radiance;
            entry.range = source.radius;
            current_.push_back(entry);
        }
        std::stable_sort(current_.begin() + static_cast<std::ptrdiff_t>(firstEmissive), current_.end(),
            [](const Entry& a, const Entry& b) { return a.id < b.id; });

        if (!hasReference_) {
            reference_.swap(current_);
            hasReference_ = true;
            return false;
        }

        bool changed = (current_.size() != reference_.size());
        const float cosAngle = std::cos((std::max)(thresholds.angleDegrees, 0.0f) * MathCore::Constants::kDegToRad);
        for (size_t i = 0; !changed && i < current_.size(); ++i) {
            changed = Differs(reference_[i], current_[i], thresholds, cosAngle);
        }
        if (changed) {
            reference_.swap(current_);
        }
        return changed;
    }

    bool LightChangeTracker::Differs(const Entry& a, const Entry& b, const Thresholds& thresholds, float cosAngle)
    {
        if (a.type != b.type || a.handle != b.handle || a.emissive != b.emissive || a.id != b.id
            || a.enabled != b.enabled) {
            return true;
        }
        if (!a.enabled) {
            return false;
        }

        const float radianceScale = (std::max)(MaxComponent(a.radiance), MaxComponent(b.radiance));
        const Vector3 radianceDelta = a.radiance - b.radiance;
        const float radianceDiff = (std::max)({ std::abs(radianceDelta.x), std::abs(radianceDelta.y), std::abs(radianceDelta.z) });
        if (radianceScale > 0.0f && radianceDiff > thresholds.radianceRatio * radianceScale) {
            return true;
        }

        const bool hasDirection = (a.type != LightType::Point);
        if (hasDirection && DirectionDiffers(a.direction, b.direction, cosAngle)) {
            return true;
        }

        const bool hasPosition = (a.type != LightType::Directional);
        if (hasPosition) {
            if (Length(a.position - b.position) > thresholds.distance
                || std::abs(a.range - b.range) > thresholds.distance) {
                return true;
            }
        }
        return false;
    }
}
