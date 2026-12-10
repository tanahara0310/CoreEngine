#pragma once

#include "Math/Vector/Vector3.h"

#include <algorithm>
#include <cmath>

namespace CoreEngine::ColorSpace
{
    /// @brief sRGB の値（0〜1）をリニアにする
    inline float SrgbToLinear(float value)
    {
        return (value <= 0.04045f) ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
    }

    /// @brief リニアの値（0〜1）を sRGB にする
    inline float LinearToSrgb(float value)
    {
        value = std::clamp(value, 0.0f, 1.0f);
        return (value <= 0.0031308f) ? value * 12.92f : 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
    }

    /// @brief sRGB の色をリニアにする
    inline Vector3 SrgbToLinear(const Vector3& color)
    {
        return Vector3{ SrgbToLinear(color.x), SrgbToLinear(color.y), SrgbToLinear(color.z) };
    }

    /// @brief リニアの色を sRGB にする
    inline Vector3 LinearToSrgb(const Vector3& color)
    {
        return Vector3{ LinearToSrgb(color.x), LinearToSrgb(color.y), LinearToSrgb(color.z) };
    }
}
