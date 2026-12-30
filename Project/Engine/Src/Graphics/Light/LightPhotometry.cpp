#include "pch.h"
#include "LightPhotometry.h"

#include "Graphics/Light/LightProfile.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace CoreEngine::LightPhotometry
{
    namespace
    {
        constexpr float kPi = std::numbers::pi_v<float>;
        /// @brief 光る球・管の半径の下限 [m]（LocalLightSample.hlsli の kTubeLightMinRadius と同じ値）
        constexpr float kMinRadius = 0.005f;

        /// @brief 光が出ていく立体角 [sr]（いちばん強い向きの光度に掛けると光束）
        float EmittedSolidAngle(const Light& light, const LightProfile* profile)
        {
            if (light.type == LightType::Area) {
                return kPi;
            }
            if (profile) {
                return (std::max)(profile->solidAngle, 1.0e-4f);
            }
            if (light.type == LightType::Spot) {
                const float outer = std::clamp(light.outerConeAngleDeg, 0.1f, 180.0f) * MathCore::Constants::kDegToRad;
                const float inner = std::clamp(light.innerConeAngleDeg * MathCore::Constants::kDegToRad, 0.0f, outer);
                return (std::max)(2.0f * kPi * (1.0f - 0.5f * (std::cos(outer) + std::cos(inner))), 1.0e-4f);
            }
            return 4.0f * kPi;
        }
    }

    Vector3 ColorOfTemperature(float kelvin)
    {
        // 黒体の色度（Kang ほかの近似式）
        const float t = std::clamp(kelvin, 1700.0f, 20000.0f);
        const float r = 1000.0f / t;
        const float x = t < 4000.0f
            ? ((-0.2661239f * r - 0.2343589f) * r + 0.8776956f) * r + 0.179910f
            : ((-3.0258469f * r + 2.1070379f) * r + 0.2226347f) * r + 0.240390f;
        const float y = t < 2222.0f ? ((-1.1063814f * x - 1.34811020f) * x + 2.18555832f) * x - 0.20219683f
            : t < 4000.0f ? ((-0.9549476f * x - 1.37418593f) * x + 2.09137015f) * x - 0.16748867f
                          : ((3.0817580f * x - 5.87338670f) * x + 3.75112997f) * x - 0.37001483f;
        const float bigX = x / y;
        const float bigZ = (1.0f - x - y) / y;
        const Vector3 color{
            (std::max)(3.2404542f * bigX - 1.5371385f - 0.4985314f * bigZ, 0.0f),
            (std::max)(-0.9692660f * bigX + 1.8760108f + 0.0415560f * bigZ, 0.0f),
            (std::max)(0.0556434f * bigX - 0.2040259f + 1.0572252f * bigZ, 0.0f),
        };
        return color * (1.0f / (0.2126729f * color.x + 0.7151522f * color.y + 0.0721750f * color.z));
    }

    Vector3 TintedColor(const Light& light)
    {
        if (!light.useTemperature) {
            return light.color;
        }
        const Vector3 tint = ColorOfTemperature(light.temperature);
        return { light.color.x * tint.x, light.color.y * tint.y, light.color.z * tint.z };
    }

    float EmitterArea(const Light& light)
    {
        if (light.type == LightType::Area) {
            return light.areaWidth * light.areaHeight;
        }
        const float radius = (std::max)(light.sourceRadius, kMinRadius);
        return light.sourceLength > 0.0f ? 2.0f * radius * light.sourceLength : kPi * radius * radius;
    }

    float ToStandardUnit(const Light& light, LightIntensityUnit unit, const LightProfile* profile)
    {
        if (light.type == LightType::Directional || unit == LightIntensityUnit::Standard) {
            return 1.0f;
        }
        // まず、正面の光度 [cd] へ直す
        const float area = (std::max)(EmitterArea(light), 1.0e-6f);
        float candela = 1.0f;
        switch (unit) {
        case LightIntensityUnit::Lumen: candela = 1.0f / EmittedSolidAngle(light, profile); break;
        case LightIntensityUnit::Nit:   candela = area; break;
        case LightIntensityUnit::ProfileScale: candela = profile ? profile->peakCandela : 1.0f; break;
        default: break;
        }
        return light.type == LightType::Area ? candela / area : candela;
    }

    float StandardIntensity(const Light& light, const LightProfile* profile)
    {
        return light.intensity * ToStandardUnit(light, light.intensityUnit, profile);
    }
}
