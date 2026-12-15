#pragma once

#include "Particle/Core/ParticleEvents.h"

#include <vector>
#include <cstdint>

namespace CoreEngine
{
// 前方宣言
struct Particle;
class ParticleLifetimeTable;
class ForceModule;
class ColorModule;
class SizeModule;
class RotationModule;
class NoiseModule;
class CollisionModule;
struct ParticleOrbitMotion;

/// @brief パーティクル更新処理クラス
/// パーティクルの物理演算・色・サイズ・回転などの更新を担当
class ParticleUpdater {
public:
    ParticleUpdater() = default;
    ~ParticleUpdater() = default;

    /// @brief 初期化（各モジュールへの参照を設定）
    void Initialize(
        ForceModule* forceModule,
        ColorModule* colorModule,
        SizeModule* sizeModule,
        RotationModule* rotationModule,
        NoiseModule* noiseModule,
        CollisionModule* collisionModule
    );

    /// @brief パーティクルリストを更新
    /// @param particles パーティクルリスト（参照渡し、寿命切れは削除）
    /// @param deltaTime フレーム時間
    /// @param gravityModifier 重力倍率（MainModuleから取得）
    /// @param orbit 粒を中心のまわりで回し、中心から離す動き（enabled が false なら動かさない）
    /// @param events 消えた粒・床に当たった粒の位置と速さを書く先（空なら書かない）
    /// @return 削除されたパーティクル数
    uint32_t UpdateParticles(
        std::vector<Particle>& particles,
        float deltaTime,
        float gravityModifier,
        const ParticleLifetimeTable& table,
        const ParticleOrbitMotion& orbit,
        const ParticleEventSink& events = {}
    );

private:
    /// @brief 単一パーティクルを更新
    /// @param particle パーティクル
    /// @param deltaTime フレーム時間
    /// @param gravityModifier 重力倍率
    void UpdateSingleParticle(Particle& particle, float deltaTime, float gravityModifier, const ParticleLifetimeTable& table,
        const ParticleOrbitMotion& orbit);

    // モジュールへの参照（ポインタ）
    ForceModule* forceModule_ = nullptr;
    ColorModule* colorModule_ = nullptr;
    SizeModule* sizeModule_ = nullptr;
    RotationModule* rotationModule_ = nullptr;
    NoiseModule* noiseModule_ = nullptr;
    CollisionModule* collisionModule_ = nullptr;
};
}
