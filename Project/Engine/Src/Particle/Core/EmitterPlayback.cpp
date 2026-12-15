#include "pch.h"
#include "EmitterPlayback.h"

#include <algorithm>
#include <cmath>

namespace CoreEngine
{
    namespace
    {
        /// 周期の長さの下限（0 で割らないため）
        constexpr float kMinDuration = 1.0e-3f;

        /// @brief バーストの n 回目の時刻（周期の中に収める）
        float BurstMoment(const ParticleBurst& burst, uint32_t index, float duration)
        {
            return std::clamp(burst.time + static_cast<float>(index) * burst.interval, 0.0f, duration);
        }
    }

    void EmitterPlayback::Play()
    {
        state_ = State::Playing;
        elapsed_ = 0.0f;
        emitRemainder_ = 0.0f;
        std::fill(burstFired_.begin(), burstFired_.end(), 0u);
    }

    uint32_t EmitterPlayback::FireBurstsUpTo(float limit, float duration, const EmissionModule::EmissionData& emission)
    {
        uint32_t total = 0;
        for (size_t i = 0; i < emission.bursts.size(); ++i) {
            const ParticleBurst& burst = emission.bursts[i];
            uint32_t& fired = burstFired_[i];
            while (fired < burst.cycles && BurstMoment(burst, fired, duration) <= limit) {
                total += burst.count;
                ++fired;
            }
        }
        return total;
    }

    uint32_t EmitterPlayback::Advance(float deltaTime, const MainModule::MainData& main,
                                      const EmissionModule::EmissionData& emission, float ratePerSecond)
    {
        if (state_ != State::Playing || deltaTime <= 0.0f) {
            return 0;
        }
        burstFired_.resize(emission.bursts.size(), 0u);

        const float duration = (std::max)(main.duration, kMinDuration);

        float time = elapsed_ + deltaTime;
        float emittingTime = deltaTime;
        uint32_t burstCount = 0;

        if (time >= duration) {
            // 今の周期の残りのバースト
            burstCount += FireBurstsUpTo(duration, duration, emission);
            if (main.looping) {
                // 越えた分は次の周期へ持ち越す。途中で丸ごと過ぎた周期のバーストも出す
                const float remainder = std::fmod(time, duration);
                const long wraps = (std::max)(std::lround((time - remainder) / duration), 1L);
                uint32_t perCycle = 0;
                for (const ParticleBurst& burst : emission.bursts) {
                    perCycle += burst.count * burst.cycles;
                }
                burstCount += static_cast<uint32_t>(wraps - 1) * perCycle;
                std::fill(burstFired_.begin(), burstFired_.end(), 0u);
                time = remainder;
                burstCount += FireBurstsUpTo(time, duration, emission);
            } else {
                // 長さまでの分だけ出して終わる
                emittingTime = (std::max)(duration - elapsed_, 0.0f);
                time = duration;
                state_ = State::Finished;
            }
        } else {
            burstCount += FireBurstsUpTo(time, duration, emission);
        }

        emitRemainder_ += (std::max)(ratePerSecond, 0.0f) * emittingTime;
        const uint32_t rateCount = static_cast<uint32_t>(emitRemainder_);
        emitRemainder_ -= static_cast<float>(rateCount);

        elapsed_ = time;
        return rateCount + burstCount;
    }

    float EmitterPlayback::GetNextBurstTime(const MainModule::MainData& main,
                                            const EmissionModule::EmissionData& emission) const
    {
        const float duration = (std::max)(main.duration, kMinDuration);
        float next = -1.0f;
        for (size_t i = 0; i < emission.bursts.size(); ++i) {
            const ParticleBurst& burst = emission.bursts[i];
            const uint32_t fired = (i < burstFired_.size()) ? burstFired_[i] : 0u;
            if (fired >= burst.cycles || burst.count == 0) {
                continue;
            }
            const float moment = BurstMoment(burst, fired, duration);
            if (next < 0.0f || moment < next) {
                next = moment;
            }
        }
        return next;
    }
}
