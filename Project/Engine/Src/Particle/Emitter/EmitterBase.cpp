#include "pch.h"
#include "Particle/Emitter/EmitterBase.h"

#include "Particle/ParticlePresetManager.h"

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
        const uint32_t count = playback_.Advance(deltaTime, mainModule_->GetData(), emissionModule_->GetData());
        if (countScale_ == 1.0f) {
            return count;
        }
        countRemainder_ += static_cast<float>(count) * (std::max)(countScale_, 0.0f);
        const float whole = std::floor(countRemainder_);
        countRemainder_ -= whole;
        return static_cast<uint32_t>(whole);
    }

    void EmitterBase::SetTexture(const std::string& texturePath)
    {
        textureAsset_.SetPath(texturePath);
        LoadTexture();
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
