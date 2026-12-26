#include "pch.h"
#include "BindPoseMesh.h"

#include "Animation/PoseEvaluator.h"
#include "Graphics/Model/ModelData.h"
#include "Graphics/Model/Skeleton/Skeleton.h"
#include "Math/MathCore.h"

namespace CoreEngine
{
    namespace
    {
        /// @brief 骨の重みを掛けて足し合わせている途中の頂点
        struct BlendedVertex {
            Vector3 position{};
            Vector3 normal{};
            Vector3 tangent{};
            float weight = 0.0f;
            float strongestWeight = 0.0f;
        };

        Vector3 NormalizedOr(const Vector3& value, const Vector3& fallback)
        {
            return (Length(value) > 0.0f) ? Normalize(value) : fallback;
        }
    }

    std::vector<Matrix4x4> MakeBindPoseJoints(const Skeleton& skeleton)
    {
        Pose pose;
        std::vector<Matrix4x4> joints;
        PoseEvaluator::WriteBindPose(skeleton, pose);
        PoseEvaluator::ComputeSkeletonSpace(skeleton, pose, joints);
        return joints;
    }

    BindPoseMesh MakeBindPoseMesh(const ModelData& model, const Skeleton& skeleton)
    {
        BindPoseMesh result;
        result.joints = MakeBindPoseJoints(skeleton);

        std::vector<BlendedVertex> blended(model.vertices.size());
        result.strongestJoints.assign(model.vertices.size(), -1);
        for (const auto& [jointName, joint] : model.skinClusterData) {
            const auto it = skeleton.jointMap.find(jointName);
            if (it == skeleton.jointMap.end()) {
                continue;
            }
            const Matrix4x4 skin = joint.inverseBindPoseMatrix * result.joints[static_cast<size_t>(it->second)];
            const Matrix4x4 normalMatrix = MathCore::Matrix::Transpose(MathCore::Matrix::Inverse(skin));
            for (const VertexWeightData& influence : joint.vertexWeights) {
                const VertexData& source = model.vertices[influence.vertexIndex];
                BlendedVertex& vertex = blended[influence.vertexIndex];
                const Vector3 position{ source.position.x, source.position.y, source.position.z };
                vertex.position += MathCore::CoordinateTransform::TransformCoord(position, skin) * influence.weight;
                vertex.normal += MathCore::CoordinateTransform::TransformNormal(source.normal, normalMatrix) * influence.weight;
                vertex.tangent += MathCore::CoordinateTransform::TransformNormal(source.tangent, skin) * influence.weight;
                vertex.weight += influence.weight;
                if (influence.weight > vertex.strongestWeight) {
                    vertex.strongestWeight = influence.weight;
                    result.strongestJoints[influence.vertexIndex] = it->second;
                }
            }
        }

        result.vertices = model.vertices;
        for (size_t i = 0; i < blended.size(); ++i) {
            const BlendedVertex& vertex = blended[i];
            if (vertex.weight <= 0.0f) {
                continue;
            }
            VertexData& out = result.vertices[i];
            const Vector3 position = vertex.position / vertex.weight;
            out.position = { position.x, position.y, position.z, 1.0f };
            out.normal = NormalizedOr(vertex.normal, out.normal);
            out.tangent = NormalizedOr(vertex.tangent, out.tangent);
        }
        return result;
    }
}
