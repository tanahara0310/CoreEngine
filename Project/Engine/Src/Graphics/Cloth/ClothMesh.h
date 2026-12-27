#pragma once

#include "Graphics/Cloth/ClothCoarsener.h"
#include "Graphics/Cloth/ClothGpuTypes.h"
#include "Math/Geometry/Shapes.h"
#include "Math/Vector/Vector3.h"

#include <cstdint>
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace CoreEngine
{
    class ClothPaint;
    struct ModelData;
    struct Skeleton;

    /// @brief 布の固定する所の決め方
    enum class ClothPinMode : int {
        TopEdge = 0,    ///< 上の辺
        BottomEdge = 1, ///< 下の辺
        LeftEdge = 2,   ///< 左の辺
        RightEdge = 3,  ///< 右の辺
        TopCorners = 4, ///< 上の両角
        VertexColor = 5, ///< 頂点カラーの赤が 0 の所
        None = 6,       ///< どこも固定しない
        JointDistance = 7, ///< 骨に近い所
        Painted = 8,    ///< 手で塗った動ける割合が 0 の所
    };

    /// @brief モデルのどこを布にして、どこを固定するか
    struct ClothShape {
        std::vector<std::string> materials; ///< 布にする材質の名前（空なら全部）
        ClothPinMode pinMode = ClothPinMode::TopEdge;
        std::string pinJoint;     ///< 固定する所を測る骨（ClothPinMode::JointDistance のとき）
        float pinRadius = 0.15f;  ///< その骨からこの距離までを固定する [m]
        std::shared_ptr<const ClothPaint> paint; ///< 手で塗った動ける割合（ClothPinMode::Painted のとき。無ければ全部 1）
        float particleSpacing = 0.0f; ///< 粗い布の粒子の間隔 [m]（0 なら、モデルの頂点をそのまま粒子にする）

        bool operator==(const ClothShape&) const = default;

        /// @brief 固定の仕方を除いて、同じ形の布になるか
        bool HasSameSurface(const ClothShape& other) const
        {
            return materials == other.materials && particleSpacing == other.particleSpacing;
        }

        /// @brief 布にする材質か
        bool IsClothMaterial(const ModelData& model, uint32_t materialIndex) const;

        /// @brief モデルの三角形を回る（いちばん細かい段。頂点の番号が範囲の外の物は飛ばす）
        /// @param isCloth true なら布の三角形、false なら布でない三角形
        void ForEachTriangle(const ModelData& model, bool isCloth,
            const std::function<void(const std::array<uint32_t, 3>&)>& fn) const;
    };

    /// @brief 粗い布の、固定の仕方に依らない分
    struct ClothCoarseSurface {
        ClothCoarsening coarsening;                ///< 頂点をまとめた点から選んだ粒子と三角形
        std::vector<ClothGpu::Follower> followers; ///< 頂点をまとめた点ごとの、面への付き方
    };

    /// @brief モデルの形から作った布の計算のデータ（作った後は変えない）
    /// @details 同じ位置の頂点は 1 つの粒子にまとめる。番号はどれもこの布の中の番号で、布の番号は 0 で埋める。
    ///          ClothShape::particleSpacing があれば、頂点からまばらに選んだ粒子だけを計算し、布の頂点は全部その面に付いて行かせる。
    struct ClothMesh {
        /// @brief 同時に解ける制約のグループの数の上限
        static constexpr uint32_t kMaxGroups = 16;

        std::vector<ClothGpu::Particle> particles;
        std::vector<bool> isSeam; ///< 粒子ごとの、布でない部分とつながっていて、いつも固定する所か
        std::vector<ClothGpu::ParticleTriangle> particleTriangles; ///< 粒子ごとに並べた、まわりの三角形
        std::vector<ClothGpu::Constraint> constraints; ///< グループの順。どのグループにも入らない分が最後
        std::vector<uint32_t> groupOffsets;            ///< グループごとの始まり（最後は、グループに入る制約の数）
        std::vector<ClothGpu::Vertex> vertices;        ///< 描く頂点。粒子に乗る布の頂点が先で、布でない頂点は後ろ（骨で動くモデルには無い）
        std::vector<ClothGpu::Follower> followers;     ///< 粗い布の面に付いて行く布の頂点（粒子を頂点そのままで作った布には無い）

        /// 粗い布だけが持つ。固定の仕方だけを変えて作り直すとき、Build に渡して使い回す
        std::shared_ptr<const ClothCoarseSurface> coarseSurface;

        BoundingBox restBounds;   ///< 最初の形の粒子を囲む箱（モデルのローカル座標）
        BoundingBox pinnedBounds; ///< 固定した粒子を囲む箱（モデルのローカル座標。固定が無ければ無効）
        float reach = 0.0f;       ///< 固定した粒子から最も遠い粒子までの、布の上の距離 [m]
        uint32_t pinnedCount = 0; ///< 固定した粒子の数
        uint32_t freeCount = 0;   ///< どの固定粒子にもつながらない粒子の数
        uint32_t clothVertexCount = 0; ///< vertices のうち、布の頂点の数
        float layerDepth = 0.0f;  ///< 厚みのある服を 1 枚の粒子で計算するとき、粒子の面から裏の面までの深さ [m]
        float maxRadius = 0.0f;   ///< 粒子のまわりの円い面の半径の、いちばん大きい値 [m]
        bool isSkinned = false;   ///< 骨で動くモデルか

        uint32_t GetGroupCount() const { return groupOffsets.empty() ? 0 : uint32_t(groupOffsets.size()) - 1; }
        uint32_t GetGroupBegin(uint32_t group) const { return groupOffsets[group]; }
        uint32_t GetGroupSize(uint32_t group) const { return groupOffsets[group + 1] - groupOffsets[group]; }
        /// @brief どのグループにも入らず、平均して解く制約の数
        uint32_t GetOverflowCount() const { return uint32_t(constraints.size()) - groupOffsets.back(); }

        /// @brief 布が count 個くらいの粒子になる、粗い布の間隔 [m]（布にする三角形が無ければ 0）
        static float EstimateSpacing(const ModelData& model, const Skeleton* skeleton, const Vector3& scale,
            const ClothShape& shape, uint32_t count);

        /// @brief モデルの形から布のデータを作る
        /// @details 骨で動くモデルは、骨の初期の姿勢の形で長さを測る。布でない部分と同じ位置にある頂点は、
        ///          継ぎ目が開かないように固定する（ClothPinMode::None のときはしない）。
        /// @param skeleton 骨で動くモデルの骨（動かないモデルは nullptr）
        /// @param scale モデルの拡大率（制約の長さと面積に掛ける。裏返しなら 1 つの軸を負にする）
        /// @param coarseSurface 同じモデル・同じ拡大率で、ClothShape::HasSameSurface の形から作った物（無ければ作る）
        /// @return 布にする三角形が 1 枚も無ければ nullptr
        static std::shared_ptr<const ClothMesh> Build(const ModelData& model, const Skeleton* skeleton,
            const Vector3& scale, const ClothShape& shape, std::shared_ptr<const ClothCoarseSurface> coarseSurface = nullptr);
    };
}
