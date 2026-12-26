#pragma once

#include "Graphics/Model/VertexData.h"
#include "Math/Matrix/Matrix4x4.h"

#include <cstdint>
#include <vector>

namespace CoreEngine
{
    struct ModelData;
    struct Skeleton;

    /// @brief 骨で動くモデルを、骨の初期の姿勢で変形した形
    struct BindPoseMesh {
        std::vector<VertexData> vertices;     ///< 変形した後の頂点（モデルの頂点と同じ並び）
        std::vector<int32_t> strongestJoints; ///< 頂点ごとの、いちばん重みの大きい骨（どの骨にも付かなければ -1）
        std::vector<Matrix4x4> joints;        ///< 骨ごとの、骨のローカル → モデルのローカル
    };

    /// @brief 骨の初期の姿勢の、骨ごとの行列（骨のローカル → モデルのローカル）を作る
    std::vector<Matrix4x4> MakeBindPoseJoints(const Skeleton& skeleton);

    /// @brief 骨の初期の姿勢の形を CPU で作る（描くときの骨の変形と同じ式）
    BindPoseMesh MakeBindPoseMesh(const ModelData& model, const Skeleton& skeleton);
}
