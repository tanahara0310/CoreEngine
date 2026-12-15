#include "pch.h"
#include "ParticleUpdater.h"
#include "Particle/Core/Particle.h"
#include "Particle/Core/ParticleLifetimeTable.h"
#include "Particle/Modules/ForceModule.h"
#include "Particle/Modules/ColorModule.h"
#include "Particle/Modules/SizeModule.h"
#include "Particle/Modules/RotationModule.h"
#include "Particle/Modules/NoiseModule.h"
#include "Particle/Modules/CollisionModule.h"
#include "Particle/Modules/VelocityModule.h"

#include <algorithm>
#include <execution>


namespace CoreEngine
{
void ParticleUpdater::Initialize(
    ForceModule* forceModule,
    ColorModule* colorModule,
    SizeModule* sizeModule,
    RotationModule* rotationModule,
    NoiseModule* noiseModule,
    CollisionModule* collisionModule
) {
    forceModule_ = forceModule;
    colorModule_ = colorModule;
    sizeModule_ = sizeModule;
    rotationModule_ = rotationModule;
    noiseModule_ = noiseModule;
    collisionModule_ = collisionModule;
}

uint32_t ParticleUpdater::UpdateParticles(
    std::vector<Particle>& particles,
    float deltaTime,
    float gravityModifier,
    const ParticleLifetimeTable& table,
    const ParticleOrbitMotion& orbit,
    const ParticleEventSink& events
) {
    // Phase 1: 並列更新
    // 各パーティクルは独立しているため par_unseq で安全に並列実行できる
    std::for_each(std::execution::par_unseq,
        particles.begin(), particles.end(),
        [this, deltaTime, gravityModifier, &table, &orbit](Particle& p) {
            p.flags &= ~ParticleFlags::kHitFloor;
            p.currentTime += deltaTime;
            if (p.currentTime < p.lifeTime) {
                UpdateSingleParticle(p, deltaTime, gravityModifier, table, orbit);
            }
        });

    // 床に当たった粒と消える粒の位置と速さを書く
    if (!events.IsEmpty()) {
        for (const Particle& p : particles) {
            const ParticleEventRecord record{ p.transform.translate, p.velocity * p.speedScale };
            if (events.floorHits && (p.flags & ParticleFlags::kHitFloor) != 0
                && events.floorHits->size() < ParticleEventSink::kMaxPerFrame) {
                events.floorHits->push_back(record);
            }
            if (events.deaths && p.currentTime >= p.lifeTime
                && events.deaths->size() < ParticleEventSink::kMaxPerFrame) {
                events.deaths->push_back(record);
            }
        }
    }

    // Phase 2: 寿命切れパーティクルをまとめて削除（シングルスレッド）
    const auto newEnd = std::remove_if(particles.begin(), particles.end(),
        [](const Particle& p) { return p.currentTime >= p.lifeTime; });

    const uint32_t destroyedCount =
        static_cast<uint32_t>(std::distance(newEnd, particles.end()));

    particles.erase(newEnd, particles.end());
    return destroyedCount;
}

void ParticleUpdater::UpdateSingleParticle(Particle& particle, float deltaTime, float gravityModifier, const ParticleLifetimeTable& table,
    const ParticleOrbitMotion& orbit) {
    // 力の適用（MainModuleのgravityModifierを考慮）
    if (forceModule_ && forceModule_->IsEnabled()) {
        forceModule_->ApplyForces(particle, deltaTime, gravityModifier);
    }

    // 位置の更新
    const float lifeRatio = particle.lifeTime > 0.0f ? MathCore::Saturate(particle.currentTime / particle.lifeTime) : 1.0f;
    particle.speedScale = table.Speed(lifeRatio, particle.seed);
    const float moveTime = deltaTime * particle.speedScale;
    particle.transform.translate.x += particle.velocity.x * moveTime;
    particle.transform.translate.y += particle.velocity.y * moveTime;
    particle.transform.translate.z += particle.velocity.z * moveTime;
    if (orbit.enabled) {
        particle.transform.translate = orbit.Apply(particle.transform.translate, moveTime);
    }

    // 色の更新（initialColorからのグラデーション）
    if (colorModule_ && colorModule_->IsEnabled()) {
        colorModule_->UpdateColor(particle, table);
    }

    // サイズの更新
    if (sizeModule_ && sizeModule_->IsEnabled()) {
        sizeModule_->UpdateSize(particle, table);
    }

    // 回転の更新
    if (rotationModule_ && rotationModule_->IsEnabled()) {
        rotationModule_->UpdateRotation(particle, deltaTime, table);
    }

    // ノイズの適用
    if (noiseModule_ && noiseModule_->IsEnabled()) {
        noiseModule_->ApplyNoise(particle, deltaTime);
    }

    // 床との当たり判定。位置を動かす処理の最後に置く
    // （ここより後で位置を変えると、床を突き抜けたまま確定してしまう）
    if (collisionModule_ && collisionModule_->IsEnabled()) {
        collisionModule_->ApplyCollision(particle, deltaTime);
    }
}
}
