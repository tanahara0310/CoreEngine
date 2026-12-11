#pragma once

#include "Graphics/Scatter/ScatterTypes.h"
#include "Math/Geometry/Shapes.h"
#include "Math/Geometry/TriangleMesh.h"
#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector3.h"

#include <cstdint>
#include <vector>

namespace CoreEngine
{
    struct ModelData;

    /// @brief 形のままの当たりの三角形の上限（超えるモデルは減らす）
    inline constexpr uint32_t kScatterCollisionMaxTriangles = 512;

    /// @brief 個体 1 つの当たりの形（モデルの空間の三角形）
    struct ScatterCollisionTemplate
    {
        std::vector<Vector3> positions;
        std::vector<Vector3> normals;
        std::vector<uint32_t> indices;

        bool IsEmpty() const { return indices.empty(); }
    };

    /// @brief モデルから当たりの形を作る
    /// @param data   モデルの形
    /// @param bounds モデルの外接箱
    /// @param kind   形の種類（カプセルは下の方の頂点から幹の太さを測る・形のままはいちばん簡単な LOD を
    ///               kScatterCollisionMaxTriangles 枚まで減らす）
    ScatterCollisionTemplate BuildScatterCollisionTemplate(const ModelData& data, const BoundingBox& bounds,
        ScatterCollision kind);

    /// @brief 当たりの形を行列で移して、まとめる三角形の材料の末尾へ足す
    /// @param out    まとめる三角形の材料
    /// @param shape  個体の当たりの形
    /// @param world  個体のワールド行列
    /// @param origin まとめる形の原点（ワールド）
    void AppendScatterCollision(Geometry::TriangleMeshInput& out, const ScatterCollisionTemplate& shape,
        const Matrix4x4& world, const Vector3& origin);
}
