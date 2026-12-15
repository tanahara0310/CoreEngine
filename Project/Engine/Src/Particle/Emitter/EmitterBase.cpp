#include "pch.h"
#include "Particle/Emitter/EmitterBase.h"

#include "Particle/ParticlePresetManager.h"

#include <algorithm>
#include <cmath>

namespace
{
    /// @brief テクスチャを指していないときに貼るテクスチャ
    constexpr const char* kDefaultTexture = "circle.png";
}

namespace CoreEngine
{
    EmitterBase::EmitterBase()
        : mainModule_(std::make_unique<MainModule>())
        , emissionModule_(std::make_unique<EmissionModule>())
        , shapeModule_(std::make_unique<ShapeModule>())
        , velocityModule_(std::make_unique<VelocityModule>())
        , colorModule_(std::make_unique<ColorModule>())
        , forceModule_(std::make_unique<ForceModule>())
        , sizeModule_(std::make_unique<SizeModule>())
        , rotationModule_(std::make_unique<RotationModule>())
        , noiseModule_(std::make_unique<NoiseModule>())
    {
    }

    EmitterBase::~EmitterBase() = default;

    void EmitterBase::FinishInitialize()
    {
        initialized_ = true;
        LoadTexture();
    }

    void EmitterBase::SetWorldMatrix(const Matrix4x4& world)
    {
        world_ = world;
    }

    Vector3 EmitterBase::GetEmitterPosition() const
    {
        return world_.GetTranslation();
    }

    float EmitterBase::GetWorldScale() const
    {
        const float x = Length(Vector3{ world_.m[0][0], world_.m[0][1], world_.m[0][2] });
        const float y = Length(Vector3{ world_.m[1][0], world_.m[1][1], world_.m[1][2] });
        const float z = Length(Vector3{ world_.m[2][0], world_.m[2][1], world_.m[2][2] });
        return (x + y + z) / 3.0f;
    }

    bool EmitterBase::ConsumeLocalDelta(Matrix4x4& outDelta)
    {
        const bool local = mainModule_->GetData().simulationSpace == MainModule::SimulationSpace::Local;
        const bool hadPrevious = hasPreviousWorld_;
        const Matrix4x4 previous = previousWorld_;
        previousWorld_ = world_;
        hasPreviousWorld_ = true;
        if (!local || !hadPrevious) {
            return false;
        }

        // 動いていなければ何もしない
        bool moved = false;
        for (int r = 0; r < 4 && !moved; ++r) {
            for (int c = 0; c < 4; ++c) {
                if (previous.m[r][c] != world_.m[r][c]) {
                    moved = true;
                    break;
                }
            }
        }
        if (!moved) {
            return false;
        }

        outDelta = MathCore::Matrix::Inverse(previous) * world_;
        return true;
    }

    uint32_t EmitterBase::AdvancePlayback(float deltaTime)
    {
        const ParticleValue& rate = emissionModule_->GetData().rateOverTime;
        const float random = rate.UsesRandom() ? RandomGenerator::GetInstance().GetFloat() : 0.0f;
        const float ratePerSecond = rate.Evaluate(GetCycleRatio(), random);
        const uint32_t count =
            playback_.Advance(deltaTime, mainModule_->GetData(), emissionModule_->GetData(), ratePerSecond);
        if (countScale_ == 1.0f) {
            return count;
        }
        countRemainder_ += static_cast<float>(count) * (std::max)(countScale_, 0.0f);
        const float whole = std::floor(countRemainder_);
        countRemainder_ -= whole;
        return static_cast<uint32_t>(whole);
    }

    float EmitterBase::GetCycleRatio() const
    {
        const float duration = mainModule_->GetData().duration;
        if (duration <= 0.0f) {
            return 0.0f;
        }
        return std::clamp(playback_.GetElapsedTime() / duration, 0.0f, 1.0f);
    }

    void EmitterBase::RefreshLifetimeTable()
    {
        ParticleLifetimeSource source;
        if (sizeModule_->IsEnabled()) {
            source.size = &sizeModule_->GetData().size;
        }
        if (velocityModule_->IsEnabled()) {
            source.speed = &velocityModule_->GetData().speedOverLifetime;
        }
        if (rotationModule_->IsEnabled()) {
            source.rotationSpeed = &rotationModule_->GetData().speedOverLifetime;
        }
        if (colorModule_->IsEnabled()) {
            source.color = &colorModule_->GetData().color;
        }
        source.custom1 = &drawSettings_.custom1;
        source.custom2 = &drawSettings_.custom2;
        lifetimeTable_.Refresh(source);
    }

    void EmitterBase::SetTexture(const std::string& texturePath)
    {
        textureAsset_.SetPath(texturePath);
        LoadTexture();
    }

    void EmitterBase::SetMaterialAsset(const Reflection::AssetRefValue& value)
    {
        material_.SetAsset(value);
        material_.Resolve();
    }

    void EmitterBase::SetTextureAsset(const Reflection::AssetRefValue& value)
    {
        if (value == textureAsset_.GetValue()) { return; }
        textureAsset_.SetValue(value);
        LoadTexture();
    }

    void EmitterBase::LoadTexture()
    {
        if (!initialized_) { return; }

        texture_ = TextureManager::GetInstance().Load(
            textureAsset_.IsSet() ? textureAsset_.GetPath() : std::string(kDefaultTexture));
    }

    void EmitterBase::SaveModulesToJson(json& out) const
    {
        json settings = ParticlePresetManager::ToJson(const_cast<EmitterBase&>(*this));
        settings.erase("billboardType");
        settings.erase("blendMode");
        out.update(settings);
    }

    void EmitterBase::LoadModulesFromJson(const json& data)
    {
        ParticlePresetManager::FromJson(*this, data);
    }
}
