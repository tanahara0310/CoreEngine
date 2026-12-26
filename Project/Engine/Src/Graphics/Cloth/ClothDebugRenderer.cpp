#include "pch.h"
#include "ClothDebugRenderer.h"

#include "EngineSystem/EngineSystem.h"
#include "Graphics/Cloth/ClothCVars.h"
#include "Graphics/Cloth/ClothSimulation.h"
#include "Graphics/Line/LineManager.h"
#include "Graphics/Render/Line/LineRendererPipeline.h"
#include "Graphics/Render/RenderDomainContext.h"

#include <vector>

namespace CoreEngine
{
    namespace
    {
        const Vector3 kStretchColor{ 0.25f, 0.95f, 0.35f };
        const Vector3 kShearColor{ 0.30f, 0.55f, 1.0f };
        const Vector3 kBendColor{ 0.95f, 0.85f, 0.25f };
        const Vector3 kOverstretchedColor{ 1.0f, 0.15f, 0.10f };
        const Vector3 kPinnedColor{ 1.0f, 0.45f, 0.85f };
        /// 赤で描く伸び
        constexpr float kOverstretched = 0.05f;
        /// 固定した粒子の印の大きさ [m]
        constexpr float kPinnedSize = 0.015f;
        constexpr float kAlpha = 0.9f;
        /// 動ける距離に限りのある粒子から、付いていく先へ引く線の色
        const Vector3 kTargetColor{ 1.0f, 0.6f, 0.1f };
        /// 布が当たる物の色
        const Vector3 kColliderColor{ 0.9f, 0.9f, 0.9f };
        constexpr float kColliderAlpha = 0.6f;

        std::vector<Line> MakeColliderLines(const ClothGpu::Collider& collider)
        {
            const Vector3& half = collider.halfExtents;
            if (collider.radius <= 0.0f) {
                return LineManager::GenerateBoxLines(collider.toCenter, half * 2.0f, collider.toAxisX, collider.toAxisY,
                    Cross(collider.toAxisX, collider.toAxisY), kColliderColor, kColliderAlpha);
            }
            if (half.y <= 0.0f) {
                return LineManager::GenerateSphereLines(collider.toCenter, collider.radius, kColliderColor, kColliderAlpha);
            }
            const Vector3 arm = collider.toAxisY * half.y;
            return LineManager::GenerateCapsuleLines(
                collider.toCenter - arm, collider.toCenter + arm, collider.radius, kColliderColor, kColliderAlpha);
        }

        void AddCloth(const ClothMeasurement& cloth, std::vector<Line>& lines)
        {
            for (const ClothGpu::Constraint& constraint : cloth.mesh->constraints) {
                const Vector3& a = cloth.positions[constraint.a];
                const Vector3& b = cloth.positions[constraint.b];
                Vector3 color = kStretchColor;
                float alpha = kAlpha;
                switch (static_cast<ClothGpu::ConstraintKind>(constraint.clothAndKind)) {
                case ClothGpu::ConstraintKind::Shear:
                    color = kShearColor;
                    alpha = kAlpha * 0.4f;
                    break;
                case ClothGpu::ConstraintKind::Bend:
                    color = kBendColor;
                    alpha = kAlpha * 0.25f;
                    break;
                default:
                    if (Distance(a, b) > constraint.restLength * (1.0f + kOverstretched)) {
                        color = kOverstretchedColor;
                    }
                    break;
                }
                lines.push_back({ a, b, color, alpha });
            }
            if (cloth.isDistanceLimited) {
                for (size_t i = 0; i < cloth.positions.size(); ++i) {
                    lines.push_back({ cloth.positions[i], cloth.targets[i], kTargetColor, kAlpha });
                }
            }
            for (size_t i = 0; i < cloth.positions.size(); ++i) {
                if ((cloth.mesh->particles[i].flags & ClothGpu::kParticlePinned) == 0) {
                    continue;
                }
                const Vector3& p = cloth.positions[i];
                for (const Vector3& axis : { Vector3{ kPinnedSize, 0.0f, 0.0f }, Vector3{ 0.0f, kPinnedSize, 0.0f },
                         Vector3{ 0.0f, 0.0f, kPinnedSize } }) {
                    lines.push_back({ p - axis, p + axis, kPinnedColor, kAlpha });
                }
            }
        }
    }

    void ClothDebugRenderer::SubmitLines(LineRendererPipeline& pipeline, const Camera* camera)
    {
        (void)camera;
        if (!ClothCVars::DebugDraw.Get()) {
            return;
        }
        RenderDomainContext* const domain = engine_ ? engine_->GetRenderDomainContext() : nullptr;
        const ClothSimulation* const simulation = domain ? domain->GetClothSimulation() : nullptr;
        if (!simulation) {
            return;
        }
        std::vector<Line> lines;
        for (const ClothMeasurement& cloth : simulation->GetMeasurements()) {
            AddCloth(cloth, lines);
        }
        for (const ClothGpu::Collider& collider : simulation->GetColliders()) {
            const std::vector<Line> shape = MakeColliderLines(collider);
            lines.insert(lines.end(), shape.begin(), shape.end());
        }
        for (const ClothGpu::CollisionTriangle& triangle : simulation->GetCollisionTriangles()) {
            lines.push_back({ triangle.a, triangle.b, kColliderColor, kColliderAlpha });
            lines.push_back({ triangle.b, triangle.c, kColliderColor, kColliderAlpha });
            lines.push_back({ triangle.c, triangle.a, kColliderColor, kColliderAlpha });
        }
        pipeline.AddLines(lines);
    }
}
