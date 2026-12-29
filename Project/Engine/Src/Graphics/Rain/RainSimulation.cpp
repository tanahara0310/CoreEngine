#include "pch.h"
#include "RainSimulation.h"

#include "Graphics/Rain/RainCVars.h"

#include <algorithm>
#include <cmath>

namespace CoreEngine
{
    namespace
    {
        constexpr float kWettingSeconds = 20.0f;      ///< 強さ 1 の雨で、濡れきるまで
        constexpr float kDryingSeconds = 180.0f;      ///< 止んでから、乾ききるまで
        constexpr float kPuddleFillSeconds = 120.0f;  ///< 強さ 1 の雨で、水たまりがいっぱいになるまで
        constexpr float kPuddleDrySeconds = 600.0f;   ///< 止んでから、水たまりが消えるまで
        constexpr float kPuddleMinAmount = 0.2f;      ///< 水たまりが増える雨の強さの下限
        constexpr float kStoppedAmount = 0.001f;      ///< これより弱ければ止んでいる

        /// @brief target へ、maxStep までの幅で近づける
        float MoveToward(float value, float target, float maxStep)
        {
            return value + std::clamp(target - value, -maxStep, maxStep);
        }
    }

    void RainSimulation::Reset()
    {
        weather_ = { .amount = RainCVars::Amount.Get(), .wetness = RainCVars::InitialWetness.Get(),
            .puddles = RainCVars::InitialPuddles.Get() };
        isAmountScripted_ = false;
    }

    void RainSimulation::Step(float deltaTime)
    {
        weather_.amount = isAmountScripted_
            ? MoveToward(weather_.amount, targetAmount_, amountPerSecond_ * deltaTime) : RainCVars::Amount.Get();
        weather_.time += deltaTime;

        const float step = deltaTime * RainCVars::TimeScale.Get();
        const bool isRaining = weather_.amount > kStoppedAmount;
        weather_.wetness +=
            isRaining ? step * weather_.amount / kWettingSeconds : -step / kDryingSeconds;
        if (!isRaining) {
            weather_.puddles -= step / kPuddleDrySeconds;
        } else if (weather_.amount >= kPuddleMinAmount) {
            weather_.puddles += step * weather_.amount / kPuddleFillSeconds;
        }
        weather_.wetness = std::clamp(weather_.wetness, 0.0f, 1.0f);
        weather_.puddles = std::clamp(weather_.puddles, 0.0f, 1.0f);
    }

    void RainSimulation::SetAmount(float amount, float seconds)
    {
        isAmountScripted_ = true;
        targetAmount_ = std::clamp(amount, 0.0f, 1.0f);
        if (seconds > 0.0f) {
            amountPerSecond_ = std::abs(targetAmount_ - weather_.amount) / seconds;
        } else {
            weather_.amount = targetAmount_;
            amountPerSecond_ = 0.0f;
        }
    }

    void RainSimulation::SetWetness(float wetness, float puddles)
    {
        weather_.wetness = std::clamp(wetness, 0.0f, 1.0f);
        weather_.puddles = std::clamp(puddles, 0.0f, 1.0f);
    }
}
