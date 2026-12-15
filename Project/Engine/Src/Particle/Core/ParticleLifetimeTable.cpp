#include "pch.h"
#include "Particle/Core/ParticleLifetimeTable.h"
#include <algorithm>

namespace CoreEngine
{
    namespace
    {
        template <class T>
        bool SameSource(const T* source, const std::optional<T>& baked)
        {
            if (!source) {
                return !baked.has_value();
            }
            return baked.has_value() && *baked == *source;
        }

        template <class T>
        void Remember(const T* source, std::optional<T>& baked)
        {
            if (source) {
                baked = *source;
            } else {
                baked.reset();
            }
        }

        float Mix(float a, float b, float f)
        {
            return a + (b - a) * f;
        }
    }

    ParticleLifetimeTable::ParticleLifetimeTable()
    {
        Bake({});
    }

    void ParticleLifetimeTable::Refresh(const ParticleLifetimeSource& source)
    {
        if (SameSource(source.size, size_) && SameSource(source.speed, speed_)
            && SameSource(source.rotationSpeed, rotationSpeed_) && SameSource(source.color, color_)
            && SameSource(source.custom1, custom1_) && SameSource(source.custom2, custom2_)) {
            return;
        }
        Bake(source);
        Remember(source.size, size_);
        Remember(source.speed, speed_);
        Remember(source.rotationSpeed, rotationSpeed_);
        Remember(source.color, color_);
        Remember(source.custom1, custom1_);
        Remember(source.custom2, custom2_);
    }

    void ParticleLifetimeTable::Bake(const ParticleLifetimeSource& source)
    {
        const Vector4 white = { 1.0f, 1.0f, 1.0f, 1.0f };
        for (uint32_t i = 0; i < kParticleCurveSamples; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kParticleCurveSamples - 1);
            ParticleLifetimeRow& row = rows_[i];
            row.sizeSpeed = {
                source.size ? source.size->EvaluateMin(t) : 1.0f,
                source.size ? source.size->EvaluateMax(t) : 1.0f,
                source.speed ? source.speed->EvaluateMin(t) : 1.0f,
                source.speed ? source.speed->EvaluateMax(t) : 1.0f,
            };
            row.rotation = {
                source.rotationSpeed ? source.rotationSpeed->EvaluateMin(t) : 1.0f,
                source.rotationSpeed ? source.rotationSpeed->EvaluateMax(t) : 1.0f,
                0.0f,
                0.0f,
            };
            row.colorMin = source.color ? source.color->EvaluateMin(t) : white;
            row.colorMax = source.color ? source.color->EvaluateMax(t) : white;
            row.custom = {
                source.custom1 ? source.custom1->EvaluateMin(t) : 0.0f,
                source.custom1 ? source.custom1->EvaluateMax(t) : 0.0f,
                source.custom2 ? source.custom2->EvaluateMin(t) : 0.0f,
                source.custom2 ? source.custom2->EvaluateMax(t) : 0.0f,
            };
        }
    }

    ParticleLifetimeTable::Span ParticleLifetimeTable::Locate(float t) const
    {
        const float x = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(kParticleCurveSamples - 1);
        const uint32_t i = (std::min)(static_cast<uint32_t>(x), kParticleCurveSamples - 2);
        return { &rows_[i], &rows_[i + 1], x - static_cast<float>(i) };
    }

    float ParticleLifetimeTable::Size(float t, uint32_t seed) const
    {
        const Span s = Locate(t);
        const float lo = Mix(s.a->sizeSpeed.x, s.b->sizeSpeed.x, s.f);
        const float hi = Mix(s.a->sizeSpeed.y, s.b->sizeSpeed.y, s.f);
        return Mix(lo, hi, ParticleRandom01(seed, ParticleRandomChannel::kSizeOverLifetime));
    }

    float ParticleLifetimeTable::Speed(float t, uint32_t seed) const
    {
        const Span s = Locate(t);
        const float lo = Mix(s.a->sizeSpeed.z, s.b->sizeSpeed.z, s.f);
        const float hi = Mix(s.a->sizeSpeed.w, s.b->sizeSpeed.w, s.f);
        return Mix(lo, hi, ParticleRandom01(seed, ParticleRandomChannel::kSpeedOverLifetime));
    }

    float ParticleLifetimeTable::RotationSpeed(float t, uint32_t seed) const
    {
        const Span s = Locate(t);
        const float lo = Mix(s.a->rotation.x, s.b->rotation.x, s.f);
        const float hi = Mix(s.a->rotation.y, s.b->rotation.y, s.f);
        return Mix(lo, hi, ParticleRandom01(seed, ParticleRandomChannel::kRotationOverLifetime));
    }

    Vector4 ParticleLifetimeTable::Color(float t, uint32_t seed) const
    {
        const Span s = Locate(t);
        const float r = ParticleRandom01(seed, ParticleRandomChannel::kColorOverLifetime);
        Vector4 result;
        result.x = Mix(Mix(s.a->colorMin.x, s.b->colorMin.x, s.f), Mix(s.a->colorMax.x, s.b->colorMax.x, s.f), r);
        result.y = Mix(Mix(s.a->colorMin.y, s.b->colorMin.y, s.f), Mix(s.a->colorMax.y, s.b->colorMax.y, s.f), r);
        result.z = Mix(Mix(s.a->colorMin.z, s.b->colorMin.z, s.f), Mix(s.a->colorMax.z, s.b->colorMax.z, s.f), r);
        result.w = Mix(Mix(s.a->colorMin.w, s.b->colorMin.w, s.f), Mix(s.a->colorMax.w, s.b->colorMax.w, s.f), r);
        return result;
    }

    Vector2 ParticleLifetimeTable::Custom(float t, uint32_t seed) const
    {
        const Span s = Locate(t);
        const float lo1 = Mix(s.a->custom.x, s.b->custom.x, s.f);
        const float hi1 = Mix(s.a->custom.y, s.b->custom.y, s.f);
        const float lo2 = Mix(s.a->custom.z, s.b->custom.z, s.f);
        const float hi2 = Mix(s.a->custom.w, s.b->custom.w, s.f);
        return {
            Mix(lo1, hi1, ParticleRandom01(seed, ParticleRandomChannel::kCustom1)),
            Mix(lo2, hi2, ParticleRandom01(seed, ParticleRandomChannel::kCustom2)),
        };
    }
}
