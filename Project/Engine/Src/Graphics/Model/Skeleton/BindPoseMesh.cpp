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

        Vector3 PositionOf(const VertexData& vertex)
        {
            return { vertex.position.x, vertex.position.y, vertex.position.z };
        }

        /// @brief モデルに重みのある骨を回る
        /// @param fn (骨の番号, 頂点を変形する行列, 頂点ごとの重みの一覧)
        template <typename Fn>
        void ForEachSkinningJoint(
            const ModelData& model, const Skeleton& skeleton, std::span<const Matrix4x4> joints, const Fn& fn)
        {
            for (const auto& [jointName, joint] : model.skinClusterData) {
                const auto it = skeleton.jointMap.find(jointName);
                if (it != skeleton.jointMap.end() && static_cast<size_t>(it->second) < joints.size()) {
                    fn(it->second, joint.inverseBindPoseMatrix * joints[static_cast<size_t>(it->second)], joint.vertexWeights);
                }
            }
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
        ForEachSkinningJoint(model, skeleton, result.joints, [&](int32_t jointIndex, const Matrix4x4& skin, const auto& weights) {
            const Matrix4x4 normalMatrix = MathCore::Matrix::Transpose(MathCore::Matrix::Inverse(skin));
            for (const VertexWeightData& influence : weights) {
                const VertexData& source = model.vertices[influence.vertexIndex];
                BlendedVertex& vertex = blended[influence.vertexIndex];
                vertex.position += MathCore::CoordinateTransform::TransformCoord(PositionOf(source), skin) * influence.weight;
                vertex.normal += MathCore::CoordinateTransform::TransformNormal(source.normal, normalMatrix) * influence.weight;
                vertex.tangent += MathCore::CoordinateTransform::TransformNormal(source.tangent, skin) * influence.weight;
                vertex.weight += influence.weight;
                if (influence.weight > vertex.strongestWeight) {
                    vertex.strongestWeight = influence.weight;
                    result.strongestJoints[influence.vertexIndex] = jointIndex;
                }
            }
        });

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

    std::vector<Vector3> MakePosedPositions(const ModelData& model, const Skeleton& skeleton,
        std::span<const Matrix4x4> joints, std::span<const uint32_t> vertices)
    {
        constexpr uint32_t kUnused = 0xffffffffu;
        std::vector<uint32_t> places(model.vertices.size(), kUnused); // 頂点の番号 → vertices の中の位置
        for (size_t i = 0; i < vertices.size(); ++i) {
            places[vertices[i]] = static_cast<uint32_t>(i);
        }

        std::vector<Vector3> positions(vertices.size());
        std::vector<float> weightSums(vertices.size(), 0.0f);
        ForEachSkinningJoint(model, skeleton, joints, [&](int32_t, const Matrix4x4& skin, const auto& weights) {
            for (const VertexWeightData& influence : weights) {
                const uint32_t place = places[influence.vertexIndex];
                if (place != kUnused) {
                    positions[place] += MathCore::CoordinateTransform::TransformCoord(
                        PositionOf(model.vertices[influence.vertexIndex]), skin) * influence.weight;
                    weightSums[place] += influence.weight;
                }
            }
        });
        for (size_t i = 0; i < positions.size(); ++i) {
            positions[i] = (weightSums[i] > 0.0f) ? positions[i] / weightSums[i] : PositionOf(model.vertices[vertices[i]]);
        }
        return positions;
    }
}
