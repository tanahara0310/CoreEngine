#pragma once

#include "Graphics/Cloth/ClothGpuTypes.h"
#include "Math/Geometry/Shapes.h"
#include "Math/Vector/Vector3.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace CoreEngine
{
    struct ModelData;

    /// @brief 布の固定する所の決め方
    enum class ClothPinMode : int {
        TopEdge = 0,    ///< 上の辺
        BottomEdge = 1, ///< 下の辺
        LeftEdge = 2,   ///< 左の辺
        RightEdge = 3,  ///< 右の辺
        TopCorners = 4, ///< 上の両角
        VertexColor = 5, ///< 頂点カラーの赤が 0 の所
        None = 6,       ///< どこも固定しない
    };

    /// @brief モデルの形から作った布の計算のデータ（作った後は変えない）
    /// @details 同じ位置の頂点は 1 つの粒子にまとめる。番号はどれもこの布の中の番号で、布の番号は 0 で埋める。
    struct ClothMesh {
        /// @brief 同時に解ける制約のグループの数の上限
        static constexpr uint32_t kMaxGroups = 16;

        std::vector<ClothGpu::Particle> particles;
        std::vector<ClothGpu::ParticleTriangle> particleTriangles; ///< 粒子ごとに並べた、まわりの三角形
        std::vector<ClothGpu::Constraint> constraints; ///< グループの順。どのグループにも入らない分が最後
        std::vector<uint32_t> groupOffsets;            ///< グループごとの始まり（最後は、グループに入る制約の数）
        std::vector<ClothGpu::Vertex> vertices;        ///< モデルの頂点と同じ並び

        BoundingBox restBounds;   ///< 最初の形の粒子を囲む箱（モデルのローカル座標）
        BoundingBox pinnedBounds; ///< 固定した粒子を囲む箱（モデルのローカル座標。固定が無ければ無効）
        float reach = 0.0f;       ///< 固定した粒子から最も遠い粒子までの、布の上の距離 [m]
        uint32_t pinnedCount = 0; ///< 固定した粒子の数
        uint32_t freeCount = 0;   ///< どの固定粒子にもつながらない粒子の数

        uint32_t GetGroupCount() const { return groupOffsets.empty() ? 0 : uint32_t(groupOffsets.size()) - 1; }
        uint32_t GetGroupBegin(uint32_t group) const { return groupOffsets[group]; }
        uint32_t GetGroupSize(uint32_t group) const { return groupOffsets[group + 1] - groupOffsets[group]; }
        /// @brief どのグループにも入らず、平均して解く制約の数
        uint32_t GetOverflowCount() const { return uint32_t(constraints.size()) - groupOffsets.back(); }

        /// @brief モデルの形から布のデータを作る
        /// @param scale モデルの拡大率（制約の長さと面積に掛ける。裏返しなら 1 つの軸を負にする）
        /// @return 三角形が 1 枚も無ければ nullptr
        static std::shared_ptr<const ClothMesh> Build(
            const ModelData& model, const Vector3& scale, ClothPinMode pinMode);
    };
}
