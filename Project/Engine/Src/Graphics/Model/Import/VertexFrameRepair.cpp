#include "pch.h"
#include "VertexFrameRepair.h"

#include "Math/Vector/Vector2.h"
#include "Math/Vector/Vector3.h"

#include <array>
#include <cmath>
#include <unordered_map>

namespace CoreEngine
{
    namespace
    {
        constexpr float kMinLengthSquared = 1.0e-12f;      // これ以下の長さ（の 2 乗）は向きとして使わない
        constexpr float kMinTangentSineSquared = 1.0e-6f;  // 接線と法線のなす角の正弦（の 2 乗）の下限
        constexpr float kMinUvSine = 1.0e-4f;              // 三角形の UV の 2 辺のなす角の正弦の下限

        /// @brief 頂点の番号 → 三角形から足した向き
        using DirectionSums = std::unordered_map<int32_t, Vector3>;

        Vector3 PositionOf(const VertexData& vertex)
        {
            return { vertex.position.x, vertex.position.y, vertex.position.z };
        }

        /// @brief 向きとして使える値か
        bool IsDirection(const Vector3& value)
        {
            const float lengthSquared = Dot(value, value);
            return std::isfinite(lengthSquared) && lengthSquared > kMinLengthSquared;
        }

        /// @brief 法線に沿う成分を除いた接線
        Vector3 RemoveNormalPart(const Vector3& tangent, const Vector3& normal)
        {
            return tangent - normal * (Dot(tangent, normal) / Dot(normal, normal));
        }

        /// @brief 法線から離れた向きの接線か
        bool IsTangent(const Vector3& tangent, const Vector3& normal)
        {
            if (!IsDirection(tangent)) {
                return false;
            }
            const Vector3 flat = RemoveNormalPart(tangent, normal);
            return Dot(flat, flat) > kMinTangentSineSquared * Dot(tangent, tangent);
        }

        /// @brief 法線に直交する適当な向き（シェーダーの BuildOrthonormalBasis の接線と同じ）
        Vector3 AnyTangent(const Vector3& normal)
        {
            const Vector3 n = Normalize(normal);
            const Vector3 up = std::abs(n.z) < 0.999f ? Vector3{ 0.0f, 0.0f, 1.0f } : Vector3{ 1.0f, 0.0f, 0.0f };
            return Normalize(Cross(up, n));
        }

        /// @brief sums にある頂点へ、その頂点を使う三角形の向きを足す
        /// @param directionOf 三角形の頂点 3 つから、足す向き（長さ = 重み）を返す
        template <class DirectionOf>
        void AddTriangleDirections(
            DirectionSums& sums, std::span<const VertexData> vertices, std::span<const int32_t> indices, DirectionOf&& directionOf)
        {
            for (size_t i = 0; i + 2 < indices.size(); i += 3) {
                std::array<DirectionSums::iterator, 3> targets;
                bool used = false;
                for (size_t k = 0; k < 3; ++k) {
                    targets[k] = sums.find(indices[i + k]);
                    used = used || targets[k] != sums.end();
                }
                if (!used) {
                    continue;
                }
                const Vector3 direction = directionOf(vertices[indices[i]], vertices[indices[i + 1]], vertices[indices[i + 2]]);
                for (const auto& target : targets) {
                    if (target != sums.end()) {
                        target->second += direction;
                    }
                }
            }
        }

        /// @brief 三角形の面の向き（長さ = 面積の 2 倍。頂点の法線があれば、その側を向く）
        Vector3 FaceDirection(const VertexData& a, const VertexData& b, const VertexData& c)
        {
            const Vector3 face = Cross(PositionOf(b) - PositionOf(a), PositionOf(c) - PositionOf(a));
            float side = 0.0f;
            for (const VertexData* vertex : { &a, &b, &c }) {
                if (IsDirection(vertex->normal)) {
                    side += Dot(face, vertex->normal);
                }
            }
            return side < 0.0f ? face * -1.0f : face;
        }

        /// @brief 三角形の +u の向き（長さ = 面積の 2 倍。UV がつぶれていれば 0）
        Vector3 UvDirection(const VertexData& a, const VertexData& b, const VertexData& c)
        {
            const Vector3 edge1 = PositionOf(b) - PositionOf(a);
            const Vector3 edge2 = PositionOf(c) - PositionOf(a);
            const Vector2 uv1 = b.texcoord - a.texcoord;
            const Vector2 uv2 = c.texcoord - a.texcoord;
            const float det = uv1.x * uv2.y - uv1.y * uv2.x;
            const float uvLengths = std::sqrt((uv1.x * uv1.x + uv1.y * uv1.y) * (uv2.x * uv2.x + uv2.y * uv2.y));
            const Vector3 direction = (edge1 * uv2.y - edge2 * uv1.y) * (det < 0.0f ? -1.0f : 1.0f);
            if (!(std::abs(det) > kMinUvSine * uvLengths) || !IsDirection(direction)) {
                return { 0.0f, 0.0f, 0.0f };
            }
            return Normalize(direction) * Length(Cross(edge1, edge2));
        }

        size_t RepairNormals(std::span<VertexData> vertices, std::span<const int32_t> indices)
        {
            DirectionSums sums;
            for (size_t i = 0; i < vertices.size(); ++i) {
                if (!IsDirection(vertices[i].normal)) {
                    sums.emplace(static_cast<int32_t>(i), Vector3{ 0.0f, 0.0f, 0.0f });
                }
            }
            if (sums.empty()) {
                return 0;
            }
            AddTriangleDirections(sums, vertices, indices, FaceDirection);
            for (const auto& [index, sum] : sums) {
                const float length = Length(sum);
                vertices[index].normal = (std::isfinite(length) && length > 0.0f) ? sum / length : Vector3{ 0.0f, 1.0f, 0.0f };
            }
            return sums.size();
        }

        size_t RepairTangents(std::span<VertexData> vertices, std::span<const int32_t> indices)
        {
            DirectionSums sums;
            for (size_t i = 0; i < vertices.size(); ++i) {
                if (!IsTangent(vertices[i].tangent, vertices[i].normal)) {
                    sums.emplace(static_cast<int32_t>(i), Vector3{ 0.0f, 0.0f, 0.0f });
                }
            }
            if (sums.empty()) {
                return 0;
            }
            AddTriangleDirections(sums, vertices, indices, UvDirection);
            for (const auto& [index, sum] : sums) {
                VertexData& vertex = vertices[index];
                const float length = Length(sum);
                const Vector3 direction = length > 0.0f ? sum / length : sum;
                vertex.tangent = IsTangent(direction, vertex.normal)
                    ? Normalize(RemoveNormalPart(direction, vertex.normal)) : AnyTangent(vertex.normal);
            }
            return sums.size();
        }
    }

    VertexFrameRepairResult RepairVertexFrames(std::span<VertexData> vertices, std::span<const int32_t> indices)
    {
        VertexFrameRepairResult result;
        result.normals = RepairNormals(vertices, indices);
        result.tangents = RepairTangents(vertices, indices);
        return result;
    }
}
