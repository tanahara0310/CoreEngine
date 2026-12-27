#pragma once

#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector3.h"

#include <string>
#include <vector>

namespace CoreEngine
{
    struct ClothShape;
    struct ModelData;
    struct Skeleton;

    /// @brief 骨に付いて動くカプセル
    struct ClothBodyCapsule {
        std::string joint; ///< 骨の名前
        Vector3 start{};   ///< 片方の端の球の中心。骨の位置からのずれを、骨の向きの座標で表す（長さはモデルのローカル）
        Vector3 end{};     ///< もう片方の端の球の中心
        float radius = 0.05f;
    };

    /// @brief 骨の位置と向き（骨の拡大率は除く）
    struct ClothBodyJointFrame {
        explicit ClothBodyJointFrame(const Matrix4x4& joint);

        Vector3 ToModel(const Vector3& local) const { return origin + axisX * local.x + axisY * local.y + axisZ * local.z; }
        Vector3 ToLocal(const Vector3& position) const;

        Vector3 origin;
        Vector3 axisX;
        Vector3 axisY;
        Vector3 axisZ;
    };

    /// @brief モデルの形に合わせて、骨ごとのカプセルを作る
    /// @details 頂点を、いちばん重みの大きい骨ごとに分け、小さい骨（指など）は親へまとめて、骨ごとに 1 つのカプセルで包む。
    /// @param cloth 布にする所（体に含めない。無ければ nullptr）
    std::vector<ClothBodyCapsule> FitClothBody(const ModelData& model, const Skeleton& skeleton, const ClothShape* cloth);
}
