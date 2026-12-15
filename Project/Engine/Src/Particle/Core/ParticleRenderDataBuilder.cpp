#include "pch.h"
#include "ParticleRenderDataBuilder.h"
#include "Camera/Camera.h"
#include "Particle/Core/Particle.h"
#include "Particle/Core/ParticleCurve.h"
#include "Particle/Core/ParticleDrawSettings.h"
#include "Particle/Core/ParticleLifetimeTable.h"
#include <algorithm>
#include <cmath>

namespace CoreEngine
{

using namespace CoreEngine::MathCore;

uint32_t ParticleRenderDataBuilder::BuildRenderData(
    const std::vector<Particle>& particles,
    const Camera* camera,
    const ParticleRenderOptions& options,
    ParticleForGPU* instancingData,
    uint32_t maxInstances
) {
    if (!camera || !instancingData) {
        return 0;
    }

    // カメラから行列を取得
    Matrix4x4 viewMatrix = camera->GetViewMatrix();
    Matrix4x4 projectionMatrix = camera->GetProjectionMatrix();
    Matrix4x4 viewProjectionMatrix = viewMatrix * projectionMatrix;
    const Vector3 cameraPosition = CameraPositionFromView(viewMatrix);

    // ビルボード行列を作成
    Matrix4x4 billboardMatrix = CreateBillboardMatrix(viewMatrix, options.billboard);

    // GPUデータの構築
    const size_t count = options.order.empty() ? particles.size() : options.order.size();
    uint32_t instanceCount = 0;
    for (size_t i = 0; i < count; ++i) {
        if (instanceCount >= maxInstances) break;
        const Particle& particle = particles[options.order.empty() ? i : options.order[i]];

        // ワールド行列を計算
        Matrix4x4 worldMatrix = CalculateWorldMatrix(particle, options, billboardMatrix, cameraPosition);

        // WVP行列を計算
        Matrix4x4 worldViewProjection = worldMatrix * viewProjectionMatrix;

        // GPU送信データに格納
        ParticleForGPU& instance = instancingData[instanceCount];
        instance.WVP = worldViewProjection;
        instance.World = worldMatrix;
        WriteParticleValues(particle, options, instance);

        ++instanceCount;
    }

    return instanceCount;
}

void ParticleRenderDataBuilder::WriteParticleValues(const Particle& particle, const ParticleRenderOptions& options,
    ParticleForGPU& instance)
{
    instance.color = particle.color;
    const float lifeRatio =
        particle.lifeTime > 0.0f ? (std::clamp)(particle.currentTime / particle.lifeTime, 0.0f, 1.0f) : 1.0f;
    instance.life = {
        lifeRatio,
        particle.currentTime,
        ParticleRandom01(particle.seed, ParticleRandomChannel::kDraw),
        0.0f };
    const Vector2 custom = options.lifetime ? options.lifetime->Custom(lifeRatio, particle.seed) : Vector2{ 0.0f, 0.0f };
    instance.custom = { custom.x, custom.y, 0.0f, 0.0f };
}

uint32_t ParticleRenderDataBuilder::BuildRibbonData(
    const std::vector<Particle>& particles,
    const Camera* camera,
    const ParticleRenderOptions& options,
    const ParticleRibbon& ribbon,
    ParticleForGPU* instancingData,
    uint32_t maxInstances
) {
    if (!camera || !instancingData) {
        return 0;
    }
    const size_t count = (std::min)(particles.size(), static_cast<size_t>(maxInstances));
    if (count < 2) {
        return 0;
    }
    const std::span<const Particle> points = std::span(particles).last(count);
    const auto pointAt = [&](size_t k) -> const Vector3& { return points[k].transform.translate; };

    const Matrix4x4 viewMatrix = camera->GetViewMatrix();
    const Matrix4x4 viewProjectionMatrix = viewMatrix * camera->GetProjectionMatrix();
    const Vector3 cameraPosition = CameraPositionFromView(viewMatrix);
    if (!BuildRibbonSides(points, ribbon, cameraPosition)) {
        return 0;
    }

    // 長さの向きの U は、帯の頭（いちばん新しい粒）から測る
    float distanceFromHead = 0.0f;
    const float tileLength = (std::max)(ribbon.tileLength, 0.01f);
    for (size_t k = count; k-- > 0;) {
        if (k + 1 < count) {
            distanceFromHead += Length(pointAt(k + 1) - pointAt(k));
        }
        const Particle& particle = points[k];
        const Vector3& position = particle.transform.translate;
        const float halfWidth = std::fabs(particle.transform.scale.x);
        const Vector3 edge = ribbonSides_[k] * halfWidth;
        const Vector3 toCamera = cameraPosition - position;
        const Vector3 tangent = pointAt(k + 1 < count ? k + 1 : k) - pointAt(k > 0 ? k - 1 : k);
        Vector3 normal = ribbon.facing == ParticleRibbonFacing::Emitter ? Cross(ribbonSides_[k], tangent) : toCamera;
        if (Dot(normal, toCamera) < 0.0f) {
            normal = normal * -1.0f;
        }
        const float normalLength = Length(normal);
        normal = normalLength > 1.0e-6f ? normal * (1.0f / normalLength) : Vector3{ 0.0f, 0.0f, -1.0f };
        const float u = ribbon.uv == ParticleRibbonUV::Tile
            ? distanceFromHead / tileLength
            : static_cast<float>(count - 1 - k) / static_cast<float>(count - 1);

        // 区間の面がカメラに背を向けるか（頂点シェーダが両端を入れ替えて表にする）
        bool backFacing = false;
        if (k + 1 < count) {
            const Vector3 middle = (position + pointAt(k + 1)) * 0.5f;
            const Vector3 faceSide = Cross(middle - cameraPosition, pointAt(k + 1) - position);
            backFacing = Dot(faceSide, ribbonSides_[k] + ribbonSides_[k + 1]) < 0.0f;
        }

        ParticleForGPU& instance = instancingData[k];
        instance.WVP = viewProjectionMatrix;
        instance.World = Matrix::Identity();
        const Vector3 top = position + edge;
        const Vector3 bottom = position - edge;
        instance.World.m[0][0] = top.x;    instance.World.m[0][1] = top.y;    instance.World.m[0][2] = top.z;
        instance.World.m[0][3] = backFacing ? 1.0f : 0.0f;
        instance.World.m[1][0] = bottom.x; instance.World.m[1][1] = bottom.y; instance.World.m[1][2] = bottom.z;
        instance.World.m[2][0] = normal.x; instance.World.m[2][1] = normal.y; instance.World.m[2][2] = normal.z;
        instance.World.m[2][3] = u;
        instance.World.m[3][0] = position.x; instance.World.m[3][1] = position.y; instance.World.m[3][2] = position.z;
        WriteParticleValues(particle, options, instance);
    }
    return static_cast<uint32_t>(count);
}

bool ParticleRenderDataBuilder::BuildRibbonSides(std::span<const Particle> points, const ParticleRibbon& ribbon,
    const Vector3& cameraPosition)
{
    const size_t count = points.size();
    ribbonSides_.resize(count);
    if (ribbon.facing == ParticleRibbonFacing::Emitter) {
        for (size_t k = 0; k < count; ++k) {
            ribbonSides_[k] = points[k].ribbonSide;
        }
        return true;
    }

    const auto pointAt = [&](size_t k) -> const Vector3& { return points[k].transform.translate; };

    // 前後の点を結ぶ向きと、カメラから点への向きの両方に直交させる
    ribbonSideValid_.assign(count, 0);
    bool anyValid = false;
    for (size_t k = 0; k < count; ++k) {
        const Vector3 tangent = pointAt(k + 1 < count ? k + 1 : k) - pointAt(k > 0 ? k - 1 : k);
        const Vector3 forward = pointAt(k) - cameraPosition;
        const Vector3 side = Cross(forward, tangent);
        const float sideLength = Length(side);
        if (sideLength > 1.0e-6f * (std::max)(Length(forward) * Length(tangent), 1.0e-12f)) {
            ribbonSides_[k] = side * (1.0f / sideLength);
            ribbonSideValid_[k] = 1;
            anyValid = true;
        }
    }
    if (!anyValid) {
        return false;
    }
    // 向きが決まらない点（重なった点・カメラの向きと揃った点）は近くの点の向きを使う
    for (size_t k = 1; k < count; ++k) {
        if (!ribbonSideValid_[k] && ribbonSideValid_[k - 1]) {
            ribbonSides_[k] = ribbonSides_[k - 1];
            ribbonSideValid_[k] = 1;
        }
    }
    for (size_t k = count - 1; k-- > 0;) {
        if (!ribbonSideValid_[k]) {
            ribbonSides_[k] = ribbonSides_[k + 1];
        }
    }
    return true;
}

Vector3 ParticleRenderDataBuilder::CameraPositionFromView(const Matrix4x4& viewMatrix)
{
    const Matrix4x4 inverse = Matrix::Inverse(viewMatrix);
    return { inverse.m[3][0], inverse.m[3][1], inverse.m[3][2] };
}

void ParticleRenderDataBuilder::SortFarToNear(const std::vector<Particle>& particles, const Vector3& cameraPosition,
    std::vector<uint32_t>& order)
{
    std::vector<float> distances(particles.size());
    order.resize(particles.size());
    for (size_t i = 0; i < particles.size(); ++i) {
        order[i] = static_cast<uint32_t>(i);
        distances[i] = DistanceSquared(particles[i].transform.translate, cameraPosition);
    }
    std::stable_sort(order.begin(), order.end(),
        [&distances](uint32_t a, uint32_t b) { return distances[a] > distances[b]; });
}

bool ParticleRenderDataBuilder::MakeVelocityAlignedMatrix(const Vector3& position, const Vector3& velocity,
    const Vector3& scale, const Vector3& cameraPosition, float velocityStretch, Matrix4x4& world)
{
    const float speed = Length(velocity);
    if (speed < 1.0e-5f) {
        return false;
    }
    const Vector3 up = velocity * (1.0f / speed);
    const Vector3 toParticle = position - cameraPosition;
    Vector3 right = Cross(up, toParticle);
    const float rightLength = Length(right);
    if (rightLength < 1.0e-5f * (std::max)(Length(toParticle), 1.0e-5f)) {
        return false;
    }
    right = right * (1.0f / rightLength);
    const Vector3 forward = Cross(right, up);
    const Vector3 axes[3] = { right * scale.x, up * (scale.y + speed * velocityStretch), forward * scale.z };

    world = Matrix::Identity();
    for (int row = 0; row < 3; ++row) {
        world.m[row][0] = axes[row].x;
        world.m[row][1] = axes[row].y;
        world.m[row][2] = axes[row].z;
    }
    world.m[3][0] = position.x;
    world.m[3][1] = position.y;
    world.m[3][2] = position.z;
    return true;
}

Matrix4x4 ParticleRenderDataBuilder::CalculateWorldMatrix(
    const Particle& particle,
    const ParticleRenderOptions& options,
    const Matrix4x4& billboardMatrix,
    const Vector3& cameraPosition
) {
    if (options.billboard == BillboardType::VelocityAligned) {
        Matrix4x4 aligned;
        if (MakeVelocityAlignedMatrix(particle.transform.translate, particle.velocity * particle.speedScale,
                particle.transform.scale, cameraPosition, options.velocityStretch, aligned)) {
            return aligned;
        }
    }
    if (options.billboard != BillboardType::None) {
        // スケールと回転のみでローカル行列を作成（位置は原点）
        Matrix4x4 scaleRotateMatrix = Matrix::MakeAffine(
            particle.transform.scale,
            particle.transform.rotate,
            Vector3{ 0.0f, 0.0f, 0.0f }  // 原点で作成
        );

        // ビルボード変換を適用（回転とスケールのみ）
        Matrix4x4 billboardedMatrix = scaleRotateMatrix * billboardMatrix;

        // 最後に位置を適用
        billboardedMatrix.m[3][0] = particle.transform.translate.x;
        billboardedMatrix.m[3][1] = particle.transform.translate.y;
        billboardedMatrix.m[3][2] = particle.transform.translate.z;

        return billboardedMatrix;
    } else {
        // ビルボードなし（モデルパーティクル）の場合は通常通り
        return MakeModelParticleWorldMatrix(particle);
    }
}

Matrix4x4 ParticleRenderDataBuilder::MakeModelParticleWorldMatrix(const Particle& particle)
{
    return Matrix::MakeAffine(
        particle.transform.scale,
        particle.transform.rotate,
        particle.transform.translate
    );
}

Matrix4x4 ParticleRenderDataBuilder::CreateBillboardMatrix(const Matrix4x4& viewMatrix, BillboardType type) {
    // 逆行列は全ケースで共通のため、必要な場合のみ1回だけ計算する
    Matrix4x4 invView;
    bool invViewComputed = false;
    auto getInvView = [&]() -> const Matrix4x4& {
        if (!invViewComputed) {
            invView = Matrix::Inverse(viewMatrix);
            invViewComputed = true;
        }
        return invView;
    };

    switch (type) {
    case BillboardType::ViewFacing:
    case BillboardType::VelocityAligned:
    {
        Matrix4x4 billboardMatrix = getInvView();
        billboardMatrix.m[3][0] = 0.0f;
        billboardMatrix.m[3][1] = 0.0f;
        billboardMatrix.m[3][2] = 0.0f;
        return billboardMatrix;
    }

    case BillboardType::YAxisOnly:
    {
        Matrix4x4 billboardMatrix = Matrix::Identity();
        const Matrix4x4& inv = getInvView();
        Vector3 cameraPos = { inv.m[3][0], inv.m[3][1], inv.m[3][2] };
        Vector3 horizontalDirection = { cameraPos.x, 0.0f, cameraPos.z };
        float horizontalLength = std::sqrt(
            horizontalDirection.x * horizontalDirection.x +
            horizontalDirection.z * horizontalDirection.z
        );

        Vector3 forward, right;
        if (horizontalLength < 0.0001f) {
            forward = { 0.0f, 0.0f, 1.0f };
            right = { 1.0f, 0.0f, 0.0f };
        } else {
            forward = {
    horizontalDirection.x / horizontalLength,
          0.0f,
horizontalDirection.z / horizontalLength
            };
            right = { -forward.z, 0.0f, forward.x };
        }

        Vector3 up = { 0.0f, 1.0f, 0.0f };
        billboardMatrix.m[0][0] = right.x;
        billboardMatrix.m[0][1] = right.y;
        billboardMatrix.m[0][2] = right.z;
        billboardMatrix.m[1][0] = up.x;
        billboardMatrix.m[1][1] = up.y;
        billboardMatrix.m[1][2] = up.z;
        billboardMatrix.m[2][0] = forward.x;
        billboardMatrix.m[2][1] = forward.y;
        billboardMatrix.m[2][2] = forward.z;

        return billboardMatrix;
    }

    case BillboardType::ScreenAligned:
    {
        Matrix4x4 billboardMatrix = Matrix::Identity();
        const Matrix4x4& inv = getInvView();
        Vector3 right = { inv.m[0][0], inv.m[0][1], inv.m[0][2] };
        Vector3 up = { inv.m[1][0], inv.m[1][1], inv.m[1][2] };
        Vector3 forward = { inv.m[2][0], inv.m[2][1], inv.m[2][2] };

        billboardMatrix.m[0][0] = right.x;
        billboardMatrix.m[0][1] = right.y;
        billboardMatrix.m[0][2] = right.z;
        billboardMatrix.m[1][0] = up.x;
        billboardMatrix.m[1][1] = up.y;
        billboardMatrix.m[1][2] = up.z;
        billboardMatrix.m[2][0] = forward.x;
        billboardMatrix.m[2][1] = forward.y;
        billboardMatrix.m[2][2] = forward.z;

        return billboardMatrix;
    }

    case BillboardType::None:
    default:
        return Matrix::Identity();
    }
}

} // namespace CoreEngine
