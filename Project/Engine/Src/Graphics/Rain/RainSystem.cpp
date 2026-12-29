#include "pch.h"
#include "RainSystem.h"

#include "Graphics/Rain/RainCVars.h"
#include "Scene/Environment/WindCVars.h"

#include <cmath>
#include <numbers>

namespace CoreEngine
{
    namespace
    {
        constexpr float kDegreesToRadians = std::numbers::pi_v<float> / 180.0f;
        /// @brief 雨の地図を作る向きの刻み [度]（傾きと、風の向き）。向きが変わると地図を全部作り直す
        constexpr float kMapTiltStepDegrees = 1.0f;
        constexpr float kMapWindStepDegrees = 15.0f;

        float RoundToStep(float value, float step) { return std::round(value / step) * step; }

        /// @brief 雨の地図を作る向き
        Vector3 BuildMapDirection()
        {
            const Vector2 wind = WindCVars::NormalizedDirection();
            const float tilt = RoundToStep(RainCVars::TiltDegrees.Get(), kMapTiltStepDegrees) * kDegreesToRadians;
            const float heading =
                RoundToStep(std::atan2(wind.y, wind.x) / kDegreesToRadians, kMapWindStepDegrees) * kDegreesToRadians;
            return { std::sin(tilt) * std::cos(heading), -std::cos(tilt), std::sin(tilt) * std::sin(heading) };
        }
    }

    bool RainSystem::Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms)
    {
        isInitialized_ = graphics && shaderPrograms && surfaceRenderer_.Initialize(graphics, shaderPrograms)
            && map_.Initialize(graphics, shaderPrograms) && rippleMap_.Initialize(graphics, shaderPrograms)
            && dropRenderer_.Initialize(graphics, shaderPrograms);
        return isInitialized_;
    }

    void RainSystem::Update(const RainWeather& weather)
    {
        state_.weather = weather;
        state_.mapDirection = BuildMapDirection();
        isActive_ = true;
    }
}
