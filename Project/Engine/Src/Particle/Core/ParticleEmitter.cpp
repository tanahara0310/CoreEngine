#include "pch.h"
#include "ParticleEmitter.h"
#include "Particle/Core/Particle.h"
#include "Particle/Modules/MainModule.h"
#include "Particle/Modules/EmissionModule.h"
#include "Particle/Modules/ShapeModule.h"
#include "Particle/Modules/VelocityModule.h"
#include "Particle/Modules/RotationModule.h"
#include "Utility/Random/RandomGenerator.h"



namespace CoreEngine
{
void ParticleEmitter::Initialize(
    MainModule* mainModule,
    EmissionModule* emissionModule,
    ShapeModule* shapeModule,
    VelocityModule* velocityModule,
    RotationModule* rotationModule
) {
    mainModule_ = mainModule;
    emissionModule_ = emissionModule;
    shapeModule_ = shapeModule;
    velocityModule_ = velocityModule;
    rotationModule_ = rotationModule;
}

uint32_t ParticleEmitter::EmitParticles(
    uint32_t count,
    const Vector3& emitterPosition,
    uint32_t maxParticles,
    float cycleRatio,
    std::vector<Particle>& outParticles
) {
    const ParticleStartRange range = mainModule_ ? mainModule_->EvaluateStartRange(cycleRatio) : ParticleStartRange{};
    uint32_t emittedCount = 0;

    for (uint32_t i = 0; i < count && outParticles.size() < maxParticles; ++i) {
        Particle newParticle = CreateParticle(emitterPosition, range);
        outParticles.push_back(newParticle);
        ++emittedCount;
    }

    return emittedCount;
}

Particle ParticleEmitter::CreateParticle(const Vector3& emitterPosition, const ParticleStartRange& range) {
    Particle particle{};
    particle.seed = (*RandomGenerator::GetInstance().GetEngine())();

    if (mainModule_ && mainModule_->IsEnabled()) {
        mainModule_->ApplyStartValues(range, particle);
    }

    // ShapeModuleから位置を生成（無効なら放出位置そのもの）
    particle.transform.translate = (shapeModule_ && shapeModule_->IsEnabled())
        ? shapeModule_->GeneratePosition(emitterPosition)
        : emitterPosition;

    // === 速度の設定 ===
    // VelocityModuleが方向を決定し、MainModuleが大きさを適用
    if (velocityModule_ && velocityModule_->IsEnabled() && mainModule_ && mainModule_->IsEnabled()) {
        velocityModule_->ApplyInitialVelocity(particle);
        const float startSpeed = MainModule::PickStartSpeed(range, particle.seed);

        // 正規化された方向ベクトルに速度の大きさを掛ける
             // （VelocityModuleが既に正規化済みのため、直接スカラー倍）
        particle.velocity = particle.velocity * startSpeed;
    }

    // === 回転速度の設定 ===
    // RotationModuleは回転速度のみを設定（初期回転はMainModuleが設定済み）
    if (rotationModule_ && rotationModule_->IsEnabled()) {
        rotationModule_->ApplyInitialRotation(particle);
    }

    return particle;
}
}
