#pragma once

#include "Collision/CollisionLayer.h"
#include "Graphics/Cloth/ClothGpuTypes.h"
#include "Math/Geometry/Shapes.h"

#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace CoreEngine
{
    class Collider;
    class CollisionWorld;
    class GameObject;

    namespace Geometry
    {
        class TriangleMesh;
    }

    /// @brief 布に当たりうる、このフレームのコライダーの一覧（全部の布で使い回す）
    class ClothColliderCandidates {
    public:
        struct Entry {
            Collider* collider = nullptr;
            BoundingBox bounds; ///< ワールドの外接箱
        };

        /// @brief 有効でトリガーでないコライダーのうち、範囲に入る物を並べ直す
        /// @param world 当たり判定の世界（無ければ空にする）
        /// @param area 全部の布が動きうる範囲（ワールド）
        void Rebuild(const CollisionWorld* world, const BoundingBox& area);

        std::span<const Entry> GetEntries() const { return entries_; }

        /// @brief そのレイヤーが当たる相手のビット集合
        uint64_t GetLayerMask(CollisionLayer layer) const;

    private:
        const CollisionWorld* world_ = nullptr;
        std::vector<Entry> entries_;
    };

    /// @brief 布 1 枚の近くにある当たる物を、GPU へ渡す形で集める
    /// @details 球・カプセル・箱は、前に集めたときの置き方を覚えておき、フレームの始めと終わりの両方を渡す。
    ///          メッシュの形は、近くの三角形だけを取り出す。布とメッシュの置き方が変わらない間は、取り出した三角形を使い回す。
    class ClothColliderCollector {
    public:
        /// @brief 布 1 枚に渡す球・カプセル・箱の数の上限
        static constexpr size_t kMaxColliders = 32;

        /// @brief 集め直す
        /// @param area 布がこのフレームで動きうる範囲（ワールド）
        /// @param layer 布のレイヤー
        /// @param self 布の持ち主（自分に付いたコライダーには当たらない）
        void Collect(const ClothColliderCandidates& candidates, const BoundingBox& area, CollisionLayer layer,
            const GameObject* self);

        /// @brief 集めた物と、覚えている置き方を忘れる
        void Reset();

        std::span<const ClothGpu::Collider> GetColliders() const { return colliders_; }
        std::span<const ClothGpu::CollisionTriangle> GetTriangles() const { return triangles_; }

        /// @brief 最後の Collect で GetTriangles の中身が変わったか
        bool AreTrianglesChanged() const { return areTrianglesChanged_; }

        /// @brief 数の上限を超えて渡せなかった三角形の数
        size_t GetDroppedTriangleCount() const { return droppedTriangles_; }

    private:
        /// @brief 球・カプセル・箱の置き方
        struct Pose {
            Vector3 center{};
            Vector3 axisX{};
            Vector3 axisY{};
        };

        /// @brief メッシュの形の置き方
        struct MeshPlacement {
            uint64_t colliderId = 0;
            const Geometry::TriangleMesh* mesh = nullptr;
            Vector3 origin{};
            Vector3 axes[3]{};
            Vector3 scale{};
            uint32_t triangleFlags = 0;

            bool operator==(const MeshPlacement& other) const;
        };

        void AddShape(const Collider& collider);
        /// @brief 近くの三角形を取り出す（布とメッシュが前と同じ範囲にあれば、前に取り出した物を使う）
        void CollectTriangles(const BoundingBox& area);
        /// @brief placements_ の三角形のうち、範囲に入る物を triangles_ へ並べる
        void ExtractTriangles(const BoundingBox& area);

        std::vector<const ClothColliderCandidates::Entry*> shapes_;
        std::vector<const Collider*> meshes_;

        std::vector<ClothGpu::Collider> colliders_;
        std::unordered_map<uint64_t, Pose> poses_;    ///< 前に集めたときの置き方（コライダーの番号で引く）
        std::unordered_map<uint64_t, Pose> newPoses_;

        std::vector<ClothGpu::CollisionTriangle> triangles_;
        std::vector<MeshPlacement> placements_;    ///< triangles_ を取り出したメッシュの置き方
        std::vector<MeshPlacement> newPlacements_;
        BoundingBox triangleArea_;                 ///< triangles_ を取り出した範囲
        int triangleLimit_ = 0;                    ///< triangles_ を取り出したときの上限
        size_t droppedTriangles_ = 0;
        bool areTrianglesChanged_ = false;
    };
}
