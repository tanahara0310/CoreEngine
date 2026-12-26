#include "pch.h"
#include "ClothColliderCollector.h"

#include "Collision/Collider.h"
#include "Collision/CollisionWorld.h"
#include "Graphics/Cloth/ClothCVars.h"
#include "Math/Geometry/Distance.h"
#include "Math/Geometry/Intersect.h"
#include "Math/Geometry/MeshView.h"
#include "Math/Geometry/Triangle.h"

#include <algorithm>
#include <iterator>

namespace CoreEngine
{
    namespace
    {
        /// 1 フレームでこれより動いた物は、離れた所へ置き直したとみなす [m]
        constexpr float kWarpDistance = 2.0f;
        /// 三角形を取り出す範囲に付ける余り [m]（布が少し動いても取り出し直さずに済む）
        constexpr float kTriangleAreaMargin = 0.3f;

        bool Contains(const BoundingBox& outer, const BoundingBox& inner)
        {
            return outer.IsValid() && Geometry::Contains(outer, inner.min) && Geometry::Contains(outer, inner.max);
        }

        /// @brief 縁が全部つながっていて、内と外がはっきりしている形か
        bool IsClosed(const Geometry::TriangleMesh& mesh)
        {
            return mesh.Stats().openEdges == 0;
        }
    }

    void ClothColliderCandidates::Rebuild(const CollisionWorld* world, const BoundingBox& area)
    {
        world_ = world;
        entries_.clear();
        if (!world) {
            return;
        }
        for (Collider* const collider : world->GetAllColliders()) {
            if (!collider || !collider->IsEnabled() || collider->IsTrigger()) {
                continue;
            }
            const BoundingBox bounds = collider->GetWorldAABB();
            if (Geometry::Intersect(bounds, area)) {
                entries_.push_back({ collider, bounds });
            }
        }
    }

    uint64_t ClothColliderCandidates::GetLayerMask(CollisionLayer layer) const
    {
        return world_ ? world_->GetLayerMask(layer) : 0;
    }

    bool ClothColliderCollector::MeshPlacement::operator==(const MeshPlacement& other) const
    {
        return colliderId == other.colliderId && mesh == other.mesh && triangleFlags == other.triangleFlags
            && origin == other.origin && scale == other.scale
            && std::equal(std::begin(axes), std::end(axes), std::begin(other.axes));
    }

    void ClothColliderCollector::Reset()
    {
        colliders_.clear();
        poses_.clear();
        triangles_.clear();
        placements_.clear();
        triangleArea_ = BoundingBox();
        droppedTriangles_ = 0;
    }

    void ClothColliderCollector::Collect(const ClothColliderCandidates& candidates, const BoundingBox& area,
        CollisionLayer layer, const GameObject* self)
    {
        const uint64_t layerMask = candidates.GetLayerMask(layer);
        shapes_.clear();
        meshes_.clear();
        for (const ClothColliderCandidates::Entry& entry : candidates.GetEntries()) {
            if (!Geometry::Intersect(entry.bounds, area) || entry.collider->GetOwner() == self
                || ((layerMask >> static_cast<uint32_t>(entry.collider->GetLayer())) & 1) == 0) {
                continue;
            }
            if (entry.collider->GetShapeType() == ColliderShapeType::Mesh) {
                meshes_.push_back(entry.collider);
            } else {
                shapes_.push_back(&entry);
            }
        }

        // 数が多すぎるときは、布の真ん中に近い物から使う
        if (shapes_.size() > kMaxColliders) {
            const Vector3 center = area.GetCenter();
            const auto isNearer = [&center](const auto* a, const auto* b) {
                return Geometry::DistancePointToAABB(center, a->bounds) < Geometry::DistancePointToAABB(center, b->bounds);
            };
            std::nth_element(shapes_.begin(), shapes_.begin() + kMaxColliders, shapes_.end(), isNearer);
            shapes_.resize(kMaxColliders);
        }

        colliders_.clear();
        newPoses_.clear();
        for (const ClothColliderCandidates::Entry* const entry : shapes_) {
            AddShape(*entry->collider);
        }
        std::swap(poses_, newPoses_);

        CollectTriangles(area);
    }

    void ClothColliderCollector::AddShape(const Collider& collider)
    {
        const Geometry::OBB box = collider.GetWorldOBB();
        ClothGpu::Collider shape;
        switch (collider.GetShapeType()) {
        case ColliderShapeType::Sphere:
            shape.radius = box.halfExtents.x;
            break;
        case ColliderShapeType::Capsule: {
            const Geometry::Capsule capsule = collider.GetWorldCapsule();
            shape.radius = capsule.radius;
            shape.halfExtents = { 0.0f, Distance(capsule.start, capsule.end) * 0.5f, 0.0f };
            break;
        }
        default:
            shape.halfExtents = box.halfExtents;
            break;
        }

        const Pose to{ box.center, box.axes[0], box.axes[1] };
        Pose from = to;
        if (const auto it = poses_.find(collider.GetId()); it != poses_.end()) {
            const Pose& old = it->second;
            if (Distance(old.center, to.center) < kWarpDistance && Dot(old.axisX, to.axisX) > 0.0f
                && Dot(old.axisY, to.axisY) > 0.0f) {
                from = old;
            }
        }
        newPoses_.emplace(collider.GetId(), to);

        shape.fromCenter = from.center;
        shape.fromAxisX = from.axisX;
        shape.fromAxisY = from.axisY;
        shape.toCenter = to.center;
        shape.toAxisX = to.axisX;
        shape.toAxisY = to.axisY;
        colliders_.push_back(shape);
    }

    void ClothColliderCollector::CollectTriangles(const BoundingBox& area)
    {
        areTrianglesChanged_ = false;
        newPlacements_.clear();
        for (const Collider* const collider : meshes_) {
            const Geometry::MeshView view = collider->GetWorldMeshView();
            if (!view.IsValid()) {
                continue;
            }
            newPlacements_.push_back({ collider->GetId(), view.mesh, view.origin,
                { view.axes[0], view.axes[1], view.axes[2] }, view.scale,
                (view.oneSided ? ClothGpu::kTriangleOneSided : 0u)
                    | (IsClosed(*view.mesh) ? ClothGpu::kTriangleClosed : 0u) });
        }
        const int limit = (std::max)(ClothCVars::MaxTriangles.Get(), 0);
        if (newPlacements_ == placements_ && limit == triangleLimit_ && Contains(triangleArea_, area)) {
            return;
        }
        areTrianglesChanged_ = true;
        std::swap(placements_, newPlacements_);
        triangleLimit_ = limit;

        triangleArea_ = area.Expanded(kTriangleAreaMargin);
        ExtractTriangles(triangleArea_);
        if (triangles_.size() > static_cast<size_t>(limit)) {
            triangleArea_ = area;
            ExtractTriangles(triangleArea_);
        }

        // 数が多すぎるときは、布の真ん中に近い物から使う
        droppedTriangles_ = 0;
        if (triangles_.size() > static_cast<size_t>(limit)) {
            droppedTriangles_ = triangles_.size() - static_cast<size_t>(limit);
            const Vector3 center = area.GetCenter();
            const auto distance = [&center](const ClothGpu::CollisionTriangle& triangle) {
                return Distance(center, Geometry::ClosestPointOnTriangle(center, triangle.a, triangle.b, triangle.c).point);
            };
            std::nth_element(triangles_.begin(), triangles_.begin() + limit, triangles_.end(),
                [&distance](const auto& a, const auto& b) { return distance(a) < distance(b); });
            triangles_.resize(static_cast<size_t>(limit));
        }
    }

    void ClothColliderCollector::ExtractTriangles(const BoundingBox& area)
    {
        triangles_.clear();
        for (const MeshPlacement& placement : placements_) {
            Geometry::MeshView view;
            view.mesh = placement.mesh;
            view.origin = placement.origin;
            std::copy(std::begin(placement.axes), std::end(placement.axes), std::begin(view.axes));
            view.scale = placement.scale;
            const bool isMirrored = view.Mirrored();
            placement.mesh->ForEachTriangleInBox(view.LocalBoxOf(area), [&](uint32_t index) {
                ClothGpu::CollisionTriangle triangle;
                view.WorldTriangle(index, triangle.a, triangle.b, triangle.c);
                if (isMirrored) {
                    std::swap(triangle.b, triangle.c);
                }
                triangle.normal = Normalize(Cross(triangle.b - triangle.a, triangle.c - triangle.a));
                triangle.flags = placement.triangleFlags;
                triangles_.push_back(triangle);
            });
        }
    }
}
