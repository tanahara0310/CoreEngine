#include "GpuParticle.hlsli"

// 更新CS: 全スロットを更新し、生存粒子のみ描画用インスタンスバッファへコンパクション書き込みする
// CPU版 ParticleUpdater::UpdateSingleParticle と同じ順序で適用する:
//   Force → 位置積分 → 軌道と放射 → Color → Size → Rotation → Noise
// 今フレーム死亡したスロットはフリーリストへ push し aliveCount を減算する。
// gReset != 0 で全スロット死亡化 + フリーリスト再構築 + カウンタ初期化を行う
// （注意: 現在は未使用。初回初期化はレンダラーの CopyBufferRegion で行う。
//   CBは1面のみでCPUが毎フレーム上書きするため、一度きりのフラグは
//   フレームパイプライン中にGPUが読む前に潰される競合がある。
//   将来「全消去」機能を作る場合は複数フレーム連続でフラグを立てる等の対策が必要）

RWStructuredBuffer<GpuParticle> gParticles : register(u0);
RWStructuredBuffer<GpuParticleInstance> gInstancing : register(u1);
RWStructuredBuffer<uint32_t> gCounters : register(u2);   // [0]=freeTop [1]=alive [2]=draw
RWStructuredBuffer<uint32_t> gFreeList : register(u3);   // 死亡スロットのスタック

StructuredBuffer<ParticleLifetimeRow> gLifetimeTable : register(t0);  // 寿命で変わる値を 64 点に焼いた表

// 寿命の割合 t で表から引いた値（粒の乱数で 1 つ目と 2 つ目の間を選ぶ。C++ の ParticleLifetimeTable と同じ式）
struct LifetimeSample
{
    float32_t size;
    float32_t speed;
    float32_t rotation;
    float32_t4 color;
    float32_t2 custom;
};

LifetimeSample SampleLifetime(float32_t t, uint32_t seed)
{
    float32_t x = saturate(t) * float32_t(kLifetimeTableSamples - 1u);
    uint32_t i = min(uint32_t(x), kLifetimeTableSamples - 2u);
    float32_t f = x - float32_t(i);
    ParticleLifetimeRow a = gLifetimeTable[i];
    ParticleLifetimeRow b = gLifetimeTable[i + 1u];
    float32_t4 sizeSpeed = lerp(a.sizeSpeed, b.sizeSpeed, f);
    float32_t2 rotation = lerp(a.rotation.xy, b.rotation.xy, f);

    LifetimeSample result;
    result.size = lerp(sizeSpeed.x, sizeSpeed.y, ParticleRandom01(seed, kRandomSizeOverLifetime));
    result.speed = lerp(sizeSpeed.z, sizeSpeed.w, ParticleRandom01(seed, kRandomSpeedOverLifetime));
    result.rotation = lerp(rotation.x, rotation.y, ParticleRandom01(seed, kRandomRotationOverLifetime));
    result.color = lerp(lerp(a.colorMin, b.colorMin, f), lerp(a.colorMax, b.colorMax, f),
                        ParticleRandom01(seed, kRandomColorOverLifetime));
    float32_t4 custom = lerp(a.custom, b.custom, f);
    result.custom = float32_t2(lerp(custom.x, custom.y, ParticleRandom01(seed, kRandomCustom1)),
                               lerp(custom.z, custom.w, ParticleRandom01(seed, kRandomCustom2)));
    return result;
}

// 速さの向きに立てた板ポリの行列（ParticleRenderDataBuilder::MakeVelocityAlignedMatrix と同じ式。
// 速さが無いか、速さがカメラの向きと重なるときは false）
bool MakeVelocityAlignedMatrix(float32_t3 position, float32_t3 velocity, float32_t3 scale, out float32_t4x4 world)
{
    world = (float32_t4x4) 0;
    const float32_t speed = length(velocity);
    if (speed < 1.0e-5f)
    {
        return false;
    }
    const float32_t3 up = velocity / speed;
    const float32_t3 toParticle = position - gCameraPosition;
    float32_t3 right = cross(up, toParticle);
    const float32_t rightLength = length(right);
    if (rightLength < 1.0e-5f * max(length(toParticle), 1.0e-5f))
    {
        return false;
    }
    right /= rightLength;
    const float32_t3 forward = cross(right, up);
    world[0] = float32_t4(right * scale.x, 0.0f);
    world[1] = float32_t4(up * (scale.y + speed * gVelocityStretch), 0.0f);
    world[2] = float32_t4(forward * scale.z, 0.0f);
    world[3] = float32_t4(position, 1.0f);
    return true;
}

// 位置を中心のまわりで回し、中心から離す（ParticleOrbitMotion::Apply と同じ式）
float32_t3 ApplyOrbit(float32_t3 position, float32_t deltaTime)
{
    float32_t3 offset = position - gOrbitCenter;

    const float32_t angularSpeed = length(gOrbitAngularVelocity);
    const float32_t angle = angularSpeed * deltaTime;
    if (angle > 1.0e-7f)
    {
        const float32_t3 axis = gOrbitAngularVelocity / angularSpeed;
        const float32_t c = cos(angle);
        const float32_t s = sin(angle);
        offset = offset * c + cross(axis, offset) * s + axis * (dot(axis, offset) * (1.0f - c));
    }

    if (gOrbitRadial != 0.0f)
    {
        const float32_t distance = length(offset);
        if (distance > 1.0e-5f)
        {
            const float32_t next = max(distance + gOrbitRadial * deltaTime, 0.0f);
            offset *= next / distance;
        }
    }
    return gOrbitCenter + offset;
}

// 角度を -π〜π に正規化（RotationModule::NormalizeAngle 相当）
float32_t NormalizeAngle(float32_t angle)
{
    angle = fmod(angle + PI, TWO_PI);
    if (angle < 0.0f)
    {
        angle += TWO_PI;
    }
    return angle - PI;
}

[numthreads(kGpuParticleGroupSize, 1, 1)]
void main(uint32_t3 dispatchThreadID : SV_DispatchThreadID)
{
    uint32_t index = dispatchThreadID.x;
    if (index >= gBufferCapacity)
    {
        return;
    }

    if (gReset != 0u)
    {
        // 全スロット死亡化 + フリーリスト再構築（全インデックスを積む）+ カウンタ初期化
        if (index == 0u)
        {
            gCounters[kCounterFreeTop] = gBufferCapacity;
            gCounters[kCounterAlive] = 0u;
            gCounters[kCounterDraw] = 0u;
        }
        gFreeList[index] = index;
        GpuParticle dead = (GpuParticle) 0;
        gParticles[index] = dead;
        return;
    }

    GpuParticle particle = gParticles[index];

    bool wasAlive = (particle.lifeTime > 0.0f) && (particle.currentTime < particle.lifeTime);
    if (!wasAlive)
    {
        // 死亡済みスロット（フリーリスト登録済み）は何もしない
        return;
    }

    // ローカルの空間なら、放出元が動いた分だけ粒も動かす
    if (gApplyLocalDelta != 0u)
    {
        particle.position = mul(float32_t4(particle.position, 1.0f), gLocalDelta).xyz;
        particle.velocity = mul(particle.velocity, (float32_t3x3) gLocalDelta);
    }

    bool alive = wasAlive;
    float32_t3 scale = particle.initialScale;
    float32_t4 color = particle.initialColor;
    float32_t speedScale = 1.0f;
    float32_t lifeRatio = 0.0f;
    float32_t2 custom = float32_t2(0.0f, 0.0f);

    if (alive)
    {
        particle.currentTime += gDeltaTime;
        lifeRatio = saturate(particle.currentTime / max(particle.lifeTime, 1e-5f));
        LifetimeSample life = SampleLifetime(lifeRatio, particle.seed);
        speedScale = life.speed;
        custom = life.custom;

        // ===== Force（ForceModule::ApplyForces 移植） =====
        if (gForceEnabled != 0u)
        {
            particle.velocity += gGravity * gGravityModifier * gDeltaTime;
            particle.velocity += gWind * gDeltaTime;
            if (gDrag > 0.0f)
            {
                float32_t dragFactor = max(0.0f, 1.0f - gDrag * gDeltaTime);
                particle.velocity *= dragFactor;
            }
            if (gUseAccelerationField != 0u)
            {
                bool inside = all(particle.position >= gFieldMin) && all(particle.position <= gFieldMax);
                if (inside)
                {
                    particle.velocity += gFieldAcceleration * gDeltaTime;
                }
            }
        }

        // ===== 位置の積分 =====
        particle.position += particle.velocity * (gDeltaTime * life.speed);
        if (gOrbitEnabled != 0u)
        {
            particle.position = ApplyOrbit(particle.position, gDeltaTime * life.speed);
        }

        // ===== Color（始めの色に表の色を掛ける） =====
        if (gColorEnabled != 0u)
        {
            color = particle.initialColor * life.color;
        }

        // ===== Size（始めの大きさに表の倍率を掛ける） =====
        if (gSizeEnabled != 0u)
        {
            scale = particle.initialScale * life.size;
        }

        // ===== Rotation（RotationModule::UpdateRotation 移植） =====
        if (gRotationEnabled != 0u)
        {
            float32_t3 rotSpeed = particle.rotationSpeed * life.rotation;
            particle.rotation += rotSpeed * gDeltaTime;
            particle.rotation = float32_t3(
                NormalizeAngle(particle.rotation.x),
                NormalizeAngle(particle.rotation.y),
                NormalizeAngle(particle.rotation.z));
        }

        // ===== Noise（NoiseModule::ApplyNoise 移植） =====
        if (gNoiseEnabled != 0u)
        {
            float32_t dampingFactor = (gNoiseDamping != 0u) ? (1.0f - lifeRatio) : 1.0f;
            float32_t timeOffset = particle.currentTime * gNoiseScrollSpeed;
            float32_t3 noiseCoord = float32_t3(
                (particle.position.x + timeOffset) * gNoiseFrequency,
                (particle.position.y + timeOffset) * gNoiseFrequency,
                (particle.position.z + particle.currentTime) * gNoiseFrequency);

            float32_t3 noiseOffset = float32_t3(
                PerlinNoise3D(noiseCoord),
                PerlinNoise3D(noiseCoord + float32_t3(100.0f, 0.0f, 0.0f)),
                PerlinNoise3D(noiseCoord + float32_t3(0.0f, 100.0f, 0.0f)));
            noiseOffset *= gNoisePositionAmount * gNoiseStrength * dampingFactor;

            particle.position += noiseOffset * gDeltaTime;
        }

        gParticles[index] = particle;
        alive = particle.currentTime < particle.lifeTime;
    }

    if (!alive)
    {
        // 今フレーム死亡: フリーリストへ push + aliveCount 減算
        // lifeTime=0 にして以後のフレームで再pushされないようにする
        particle.lifeTime = 0.0f;
        gParticles[index] = particle;

        uint32_t pushIndex;
        InterlockedAdd(gCounters[kCounterFreeTop], 1u, pushIndex);
        gFreeList[pushIndex] = index;
        InterlockedAdd(gCounters[kCounterAlive], uint32_t(-1));
        return;
    }

    // 生存粒子のみインスタンスバッファへコンパクション書き込み（ExecuteIndirect 用）
    GpuParticleInstance instance = (GpuParticleInstance) 0;
    float32_t4x4 alignedWorld;
    if (gVelocityAligned != 0u
        && MakeVelocityAlignedMatrix(particle.position, particle.velocity * speedScale, scale, alignedWorld))
    {
        instance.World = alignedWorld;
    }
    else
    {
        // CPU版 CalculateWorldMatrix と同じ:
        // スケール×回転（MakeAffine と同一の回転順序）を原点で作り、
        // ビルボード行列を掛けてから平行移動を設定する（行ベクトル規約 -Zpr）
        float32_t cx = cos(particle.rotation.x);
        float32_t sx = sin(particle.rotation.x);
        float32_t cy = cos(particle.rotation.y);
        float32_t sy = sin(particle.rotation.y);
        float32_t cz = cos(particle.rotation.z);
        float32_t sz = sin(particle.rotation.z);

        float32_t4x4 scaleRotate = float32_t4x4(
            scale.x * (cy * cz),                 scale.x * (cy * sz),                 scale.x * (-sy),      0.0f,
            scale.y * (sx * sy * cz - cx * sz),  scale.y * (sx * sy * sz + cx * cz),  scale.y * (sx * cy),  0.0f,
            scale.z * (cx * sy * cz + sx * sz),  scale.z * (cx * sy * sz - sx * cz),  scale.z * (cx * cy),  0.0f,
            0.0f,                                0.0f,                                0.0f,                 1.0f);

        float32_t4x4 world = mul(scaleRotate, gBillboardMatrix);
        world[3] = float32_t4(particle.position, 1.0f);
        instance.World = world;
    }
    instance.WVP = mul(instance.World, gViewProjection);
    instance.Color = color * gColorScale;
    instance.Life = float32_t4(lifeRatio, particle.currentTime, ParticleRandom01(particle.seed, kRandomDraw), 0.0f);
    instance.Custom = float32_t4(custom, 0.0f, 0.0f);

    uint32_t writeIndex;
    InterlockedAdd(gCounters[kCounterDraw], 1u, writeIndex);
    gInstancing[writeIndex] = instance;
}
