#include "pch.h"
#include "ClothMeasurement.h"

#include "Graphics/Cloth/ClothMesh.h"

#include <algorithm>
#include <cmath>

namespace CoreEngine
{
    namespace
    {
        /// @brief 当たる物の表面からの距離（中では負）
        float DistanceToSurface(const ClothGpu::Collider& collider, const Vector3& position)
        {
            const Vector3 offset = position - collider.toCenter;
            const Vector3 axisZ = Cross(collider.toAxisX, collider.toAxisY);
            const Vector3 outside{ std::abs(Dot(offset, collider.toAxisX)) - collider.halfExtents.x,
                std::abs(Dot(offset, collider.toAxisY)) - collider.halfExtents.y,
                std::abs(Dot(offset, axisZ)) - collider.halfExtents.z };
            const Vector3 above{ (std::max)(outside.x, 0.0f), (std::max)(outside.y, 0.0f), (std::max)(outside.z, 0.0f) };
            return Length(above) + (std::min)((std::max)({ outside.x, outside.y, outside.z }), 0.0f) - collider.radius;
        }
    }

    ClothMeasurement MeasureCloth(
        const ClothMeasurementSource& source, const Vector4* positions, const ClothGpu::Target* targets)
    {
        const ClothMesh& mesh = *source.mesh;
        ClothMeasurement result;
        result.id = source.id;
        result.mesh = source.mesh;
        result.rate = source.rate;

        result.positions.reserve(mesh.particles.size());
        result.targets.reserve(mesh.particles.size());
        result.colliders = source.colliders;
        result.isDistanceLimited = source.maxDistance < kClothUnlimitedDistance;
        for (size_t i = 0; i < mesh.particles.size(); ++i) {
            const Vector3 position{ positions[i].x, positions[i].y, positions[i].z };
            const float distance = Distance(position, targets[i].to);
            result.positions.push_back(position + source.origin);
            result.targets.push_back(targets[i].to + source.origin);
            if ((mesh.particles[i].flags & ClothGpu::kParticlePinned) != 0) {
                result.maxPinError = (std::max)(result.maxPinError, distance);
                continue;
            }
            result.maxDistanceExcess = (std::max)(
                result.maxDistanceExcess, distance - mesh.particles[i].distanceRatio * source.maxDistance);
            for (const ClothGpu::Collider& collider : source.colliders) {
                result.maxPenetration =
                    (std::max)(result.maxPenetration, -DistanceToSurface(collider, result.positions[i]));
            }
        }

        double total = 0.0;
        size_t count = 0;
        for (const ClothGpu::Constraint& constraint : mesh.constraints) {
            if (constraint.clothAndKind != static_cast<uint32_t>(ClothGpu::ConstraintKind::Stretch)) {
                continue;
            }
            const float length = Distance(result.positions[constraint.a], result.positions[constraint.b]);
            const float stretch = (std::max)(length / constraint.restLength - 1.0f, 0.0f);
            total += stretch;
            ++count;
            if (stretch > result.maxStretch) {
                result.maxStretch = stretch;
                result.maxStretchParticle = constraint.a;
            }
        }
        result.averageStretch = (count > 0) ? static_cast<float>(total / static_cast<double>(count)) : 0.0f;
        return result;
    }
}
