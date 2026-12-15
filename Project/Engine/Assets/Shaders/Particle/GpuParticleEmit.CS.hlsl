#include "GpuParticle.hlsli"

// 放出CS: フリーリストから死亡スロットを確保して gEmitCount 個の粒子を書き込む
// CPU版 ParticleEmitter::CreateParticle と同じ順序・数式で初期化する:
//   Main(サイズ/回転/色/寿命) → Shape(位置) → Velocity(方向)×Main(速さ) → Rotation(回転速度)

RWStructuredBuffer<GpuParticle> gParticles : register(u0);
RWStructuredBuffer<uint32_t> gCounters : register(u1);   // [0]=freeTop [1]=alive [2]=draw
RWStructuredBuffer<uint32_t> gFreeList : register(u2);   // 死亡スロットのスタック

// ============================================================
// Shape: 放出位置の生成（ShapeModule::GeneratePosition 移植）
// ============================================================

// 平面指定つきの円周座標
float32_t3 CirclePlanePosition(float32_t cosA, float32_t sinA, float32_t r, uint32_t plane)
{
    if (plane == kCirclePlaneXY)
    {
        return float32_t3(cosA * r, sinA * r, 0.0f);
    }
    if (plane == kCirclePlaneYZ)
    {
        return float32_t3(0.0f, cosA * r, sinA * r);
    }
    return float32_t3(cosA * r, 0.0f, sinA * r); // XZ（既定）
}

float32_t3 GenerateShapeOffset(inout uint32_t state)
{
    switch (gShapeType)
    {
    case kShapeBox:
        return float32_t3(
            RandSigned(state) * gShapeScale.x,
            RandSigned(state) * gShapeScale.y,
            RandSigned(state) * gShapeScale.z);

    case kShapeSphere:
    {
        float32_t3 dir = float32_t3(RandSigned(state), RandSigned(state), RandSigned(state));
        float32_t len = length(dir);
        if (len > 0.0f) { dir /= len; }
        float32_t r = (gShapeEmitFromSurface != 0u)
            ? gShapeRadius
            : pow(Rand01(state), 1.0f / 3.0f) * gShapeRadius;
        return dir * r;
    }

    case kShapeCircle:
    {
        float32_t angle = RandRange(state, 0.0f, TWO_PI);
        float32_t r = sqrt(Rand01(state)) * gShapeRadius;
        return CirclePlanePosition(cos(angle), sin(angle), r, gShapeCirclePlane);
    }

    case kShapeCone:
    {
        float32_t circleAngle = RandRange(state, 0.0f, TWO_PI);
        float32_t height = Rand01(state) * gShapeHeight;
        float32_t coneRadius = height * tan(gShapeAngleRad);
        float32_t r = sqrt(Rand01(state)) * coneRadius;
        return float32_t3(cos(circleAngle) * r, height, sin(circleAngle) * r);
    }

    case kShapeHemisphere:
    {
        float32_t3 dir = float32_t3(RandSigned(state), abs(RandSigned(state)), RandSigned(state));
        float32_t len = length(dir);
        if (len > 0.0f) { dir /= len; }
        float32_t r = (gShapeEmitFromSurface != 0u)
            ? gShapeRadius
            : pow(Rand01(state), 1.0f / 3.0f) * gShapeRadius;
        return dir * r;
    }

    case kShapeRing:
    {
        float32_t angle = RandRange(state, 0.0f, TWO_PI);
        float32_t r = gShapeInnerRadius + sqrt(Rand01(state)) * (gShapeRadius - gShapeInnerRadius);
        return CirclePlanePosition(cos(angle), sin(angle), r, gShapeCirclePlane);
    }

    case kShapeLine:
    {
        float32_t3 dir = gShapeEmissionDirection;
        float32_t len = length(dir);
        dir = (len > 0.0f) ? dir / len : float32_t3(0.0f, 1.0f, 0.0f);
        float32_t linePos = RandSigned(state) * gShapeScale.x;
        return dir * linePos;
    }

    case kShapeCylinder:
    {
        float32_t angle = RandRange(state, 0.0f, TWO_PI);
        float32_t height = RandSigned(state) * (gShapeHeight * 0.5f);
        float32_t r;
        if (gShapeEmitFromSurface != 0u)
        {
            if (Rand01(state) < 0.8f)
            {
                r = gShapeRadius; // 側面
            }
            else
            {
                r = sqrt(Rand01(state)) * gShapeRadius; // 上下面
                height = (height > 0.0f) ? (gShapeHeight * 0.5f) : (-gShapeHeight * 0.5f);
            }
        }
        else
        {
            r = sqrt(Rand01(state)) * gShapeRadius;
        }
        return float32_t3(cos(angle) * r, height, sin(angle) * r);
    }

    case kShapeEdge:
    {
        float32_t3 dir = float32_t3(RandSigned(state), RandSigned(state), RandSigned(state));
        float32_t len = length(dir);
        if (len > 0.0f) { dir /= len; }
        return dir * gShapeRadius;
    }

    case kShapeCircleHalf:
    {
        bool top = Rand01(state) < 0.5f;
        float32_t minAngle, maxAngle;
        if (top)
        {
            minAngle = 5.0f * PI / 6.0f;
            maxAngle = 7.0f * PI / 6.0f;
        }
        else if (Rand01(state) < 0.5f)
        {
            minAngle = 11.0f * PI / 6.0f;
            maxAngle = TWO_PI;
        }
        else
        {
            minAngle = 0.0f;
            maxAngle = PI / 6.0f;
        }
        float32_t angle = RandRange(state, minAngle, maxAngle);
        return CirclePlanePosition(cos(angle), sin(angle), gShapeRadius, gShapeCirclePlane);
    }

    case kShapePoint:
    default:
        return float32_t3(0.0f, 0.0f, 0.0f);
    }
}

// ============================================================
// Velocity: 初期速度方向（VelocityModule::ApplyInitialVelocity 移植）
// ============================================================

/// @brief axis のまわりの円すい（半分の角 gVelocitySpreadRad）の中から、向きを均等に選ぶ
float32_t3 SpreadDirection(float32_t3 axis, inout uint32_t state)
{
    float32_t cosAngle = RandRange(state, cos(gVelocitySpreadRad), 1.0f);
    float32_t sinAngle = sqrt(max(0.0f, 1.0f - cosAngle * cosAngle));
    float32_t turn = RandRange(state, 0.0f, 2.0f * PI);

    float32_t3 helper = abs(axis.y) < 0.99f ? float32_t3(0.0f, 1.0f, 0.0f) : float32_t3(1.0f, 0.0f, 0.0f);
    float32_t3 side = normalize(cross(helper, axis));
    float32_t3 up = cross(axis, side);
    return axis * cosAngle + (side * cos(turn) + up * sin(turn)) * sinAngle;
}

float32_t3 GenerateVelocityDirection(inout uint32_t state)
{
    if (gVelocityEnabled == 0u)
    {
        return float32_t3(0.0f, 1.0f, 0.0f); // モジュール無効時は上向き
    }

    float32_t3 dir = gVelocityDirection;
    if (gVelocityUseRandomDir != 0u)
    {
        // ランダム単位方向 + 揺らぎ幅
        dir = float32_t3(RandSigned(state), RandSigned(state), RandSigned(state));
        float32_t len = length(dir);
        if (len > 0.0f) { dir /= len; }
        dir += float32_t3(
            RandRange(state, -gVelocityRandomRange.x, gVelocityRandomRange.x),
            RandRange(state, -gVelocityRandomRange.y, gVelocityRandomRange.y),
            RandRange(state, -gVelocityRandomRange.z, gVelocityRandomRange.z));
    }

    float32_t len2 = length(dir);
    dir = (len2 > 0.0f) ? dir / len2 : float32_t3(0.0f, 1.0f, 0.0f);
    if (gVelocityUseRandomDir == 0u && gVelocitySpreadRad > 0.0f)
    {
        dir = SpreadDirection(dir, state);
    }
    return dir;
}

// ============================================================
// Rotation: 初期回転速度（RotationModule::ApplyInitialRotation 移植）
// ============================================================

float32_t RotationDirectionFactor(inout uint32_t state)
{
    switch (gRotationDirectionMode)
    {
    case kRotDirClockwise:
        return 1.0f;
    case kRotDirCounterClockwise:
        return -1.0f;
    case kRotDirRandom:
    case kRotDirBoth:
    default:
        return (Rand01(state) < 0.5f) ? -1.0f : 1.0f;
    }
}

float32_t3 GenerateRotationSpeed(inout uint32_t state)
{
    if (gRotationEnabled == 0u)
    {
        return float32_t3(0.0f, 0.0f, 0.0f);
    }

    if (gRotationUse2D != 0u)
    {
        float32_t speed = ApplyRotRandomness(state, gRotation2DSpeed, gRotation2DSpeedRandomness);
        speed *= RotationDirectionFactor(state);
        return float32_t3(0.0f, 0.0f, speed);
    }

    return float32_t3(
        ApplyRotRandomness(state, gRotationSpeed3D.x, gRotationSpeedRandomness3D.x),
        ApplyRotRandomness(state, gRotationSpeed3D.y, gRotationSpeedRandomness3D.y),
        ApplyRotRandomness(state, gRotationSpeed3D.z, gRotationSpeedRandomness3D.z));
}

// ============================================================
// メイン
// ============================================================

[numthreads(kGpuParticleGroupSize, 1, 1)]
void main(uint32_t3 dispatchThreadID : SV_DispatchThreadID)
{
    uint32_t threadIndex = dispatchThreadID.x;
    if (threadIndex >= gEmitCount)
    {
        return;
    }

    // ===== 実効容量の厳密な制限（CPU版の maxParticles と同等） =====
    uint32_t prevAlive;
    InterlockedAdd(gCounters[kCounterAlive], 1u, prevAlive);
    if (prevAlive >= gEffectiveCapacity)
    {
        InterlockedAdd(gCounters[kCounterAlive], uint32_t(-1)); // 取り消し
        return;
    }

    // ===== フリーリストから死亡スロットをpop =====
    uint32_t prevTop;
    InterlockedAdd(gCounters[kCounterFreeTop], uint32_t(-1), prevTop);
    if (prevTop == 0u || prevTop > gBufferCapacity)
    {
        // 空（またはアンダーフローの巻き戻り値）: 書き戻してスキップ
        InterlockedAdd(gCounters[kCounterFreeTop], 1u);
        InterlockedAdd(gCounters[kCounterAlive], uint32_t(-1));
        return;
    }
    uint32_t slot = gFreeList[prevTop - 1u];

    uint32_t state = WangHash(slot * 747796405u + gFrameSeed * 2891336453u + threadIndex + 1u);

    GpuParticle particle;
    uint32_t seed = WangHash(state);
    particle.seed = seed;

    // ===== Main: 始めの大きさ・回転・色・寿命（範囲の間を粒の乱数で選ぶ） =====
    float32_t3 size = float32_t3(
        lerp(gStartSizeMin.x, gStartSizeMax.x, ParticleRandom01(seed, kRandomStartSizeX)),
        lerp(gStartSizeMin.y, gStartSizeMax.y, ParticleRandom01(seed, gStartSize3D != 0u ? kRandomStartSizeY : kRandomStartSizeX)),
        lerp(gStartSizeMin.z, gStartSizeMax.z, ParticleRandom01(seed, gStartSize3D != 0u ? kRandomStartSizeZ : kRandomStartSizeX)));
    particle.initialScale = max(size, 0.0f) * gEmitterScale;
    particle.rotation = float32_t3(
        ApplyMainRandomness(state, gStartRotation.x, gStartRotationRandomness),
        ApplyMainRandomness(state, gStartRotation.y, gStartRotationRandomness),
        ApplyMainRandomness(state, gStartRotation.z, gStartRotationRandomness));
    float32_t4 color = lerp(gStartColorMin, gStartColorMax, ParticleRandom01(seed, kRandomStartColor));
    if (gStartColorJitter > 0.0f)
    {
        float32_t4 jitter = float32_t4(
            ParticleRandom01(seed, kRandomColorJitter + 0u),
            ParticleRandom01(seed, kRandomColorJitter + 1u),
            ParticleRandom01(seed, kRandomColorJitter + 2u),
            ParticleRandom01(seed, kRandomColorJitter + 3u));
        color *= max(1.0f + gStartColorJitter * (2.0f * jitter - 1.0f), 0.0f);
    }
    particle.initialColor = color;
    particle.lifeTime = max(lerp(gStartLifetimeMin, gStartLifetimeMax, ParticleRandom01(seed, kRandomStartLifetime)), kMinParticleLifetime);
    particle.currentTime = 0.0f;

    // ===== Shape: 放出元から見た位置 =====
    float32_t3 position = float32_t3(0.0f, 0.0f, 0.0f);
    if (gShapeEnabled != 0u)
    {
        position += GenerateShapeOffset(state);
        if (gShapeRandomPositionRange > 0.0f)
        {
            position += float32_t3(
                RandRange(state, -gShapeRandomPositionRange, gShapeRandomPositionRange),
                RandRange(state, -gShapeRandomPositionRange, gShapeRandomPositionRange),
                RandRange(state, -gShapeRandomPositionRange, gShapeRandomPositionRange));
        }
    }
    particle.position = mul(float32_t4(position, 1.0f), gEmitterWorld).xyz;

    // ===== Velocity: 方向 × Main: 速さ =====
    float32_t3 direction = GenerateVelocityDirection(state);
    float32_t speed = lerp(gStartSpeedMin, gStartSpeedMax, ParticleRandom01(seed, kRandomStartSpeed));
    particle.velocity = mul(direction * speed, (float32_t3x3) gEmitterWorld);

    // ===== Rotation: 回転速度 =====
    particle.rotationSpeed = GenerateRotationSpeed(state);

    particle.pad1 = 0.0f;
    particle.pad2 = 0.0f;

    gParticles[slot] = particle;
}
