#include "pch.h"
#include "ClothFollowers.h"

#include "Math/Geometry/Triangle.h"

#include <algorithm>
#include <limits>

namespace CoreEngine
{
    namespace
    {
        constexpr float kTinyLength = 1.0e-12f;

        /// @brief 面の上の点と、そこでの枠
        struct SurfacePoint {
            Vector3 position{};
            Vector3 tangent{};
            Vector3 bitangent{};
            Vector3 normal{};

            Vector3 ToFrame(const Vector3& v) const { return { Dot(v, tangent), Dot(v, bitangent), Dot(v, normal) }; }
        };

        /// @brief 面の上の点を求める（ClothWriteFollowers.CS.hlsl の EvaluateClothSurface と同じ式）
        SurfacePoint Evaluate(const ClothSurface& surface, const ClothGpu::Follower& follower)
        {
            const std::array<float, 3> weights{
                1.0f - follower.weightB - follower.weightC, follower.weightB, follower.weightC };
            Vector3 flat{};
            Vector3 normalSum{};
            for (size_t i = 0; i < 3; ++i) {
                flat += surface.positions[follower.particles[i]] * weights[i];
                normalSum += surface.normals[follower.particles[i]] * weights[i];
            }
            SurfacePoint point;
            point.position = flat;
            for (size_t i = 0; i < 3; ++i) {
                const Vector3& normal = surface.normals[follower.particles[i]];
                const float height = Dot(flat - surface.positions[follower.particles[i]], normal);
                point.position = point.position - normal * (ClothGpu::kFollowerCurve * weights[i] * height);
            }
            point.normal = normalSum / (std::max)(Length(normalSum), kTinyLength);
            const Vector3 side = surface.positions[follower.particles[1]] - surface.positions[follower.particles[0]];
            const Vector3 along = side - point.normal * Dot(side, point.normal);
            point.tangent = along / (std::max)(Length(along), kTinyLength);
            point.bitangent = Cross(point.normal, point.tangent);
            return point;
        }

        /// @brief 三角形の上の点を、2 つ目と 3 つ目の頂点の重みで表す
        void SetWeights(ClothGpu::Follower& follower, const Vector3& point, const Vector3& a, const Vector3& b, const Vector3& c)
        {
            const Vector3 ab = b - a;
            const Vector3 ac = c - a;
            const Vector3 ap = point - a;
            const float bb = Dot(ab, ab);
            const float bc = Dot(ab, ac);
            const float cc = Dot(ac, ac);
            const float determinant = (std::max)(bb * cc - bc * bc, (std::numeric_limits<float>::min)());
            follower.weightB = std::clamp((cc * Dot(ap, ab) - bc * Dot(ap, ac)) / determinant, 0.0f, 1.0f);
            follower.weightC = std::clamp((bb * Dot(ap, ac) - bc * Dot(ap, ab)) / determinant, 0.0f, 1.0f - follower.weightB);
        }
    }

    std::vector<ClothGpu::Follower> AttachToCloth(const ClothSurface& surface, std::span<const ClothFollowerPoint> points)
    {
        std::vector<std::vector<uint32_t>> around(surface.positions.size()); // 粒子ごとの、まわりの三角形
        for (uint32_t t = 0; t < uint32_t(surface.triangles.size()); ++t) {
            for (const uint32_t particle : surface.triangles[t]) {
                around[particle].push_back(t);
            }
        }
        // 粒子ごとの、まわりの三角形と、その三角形の粒子のまわりの三角形
        std::vector<std::vector<uint32_t>> candidates(around.size());
        for (size_t i = 0; i < around.size(); ++i) {
            for (const uint32_t triangle : around[i]) {
                for (const uint32_t particle : surface.triangles[triangle]) {
                    candidates[i].insert(candidates[i].end(), around[particle].begin(), around[particle].end());
                }
            }
            std::sort(candidates[i].begin(), candidates[i].end());
            candidates[i].erase(std::unique(candidates[i].begin(), candidates[i].end()), candidates[i].end());
        }

        std::vector<ClothGpu::Follower> followers;
        followers.reserve(points.size());
        for (const ClothFollowerPoint& point : points) {
            ClothGpu::Follower follower;
            float nearest = (std::numeric_limits<float>::max)();
            Vector3 onSurface = point.position;
            for (const uint32_t triangle : candidates[point.owner]) {
                const auto& [a, b, c] = surface.triangles[triangle];
                const Vector3 closest = Geometry::ClosestPointOnTriangle(
                    point.position, surface.positions[a], surface.positions[b], surface.positions[c]).point;
                if (const float distance = Distance(closest, point.position); distance < nearest) {
                    nearest = distance;
                    onSurface = closest;
                    std::copy_n(surface.triangles[triangle].begin(), 3, follower.particles);
                }
            }
            SetWeights(follower, onSurface, surface.positions[follower.particles[0]],
                surface.positions[follower.particles[1]], surface.positions[follower.particles[2]]);
            const SurfacePoint place = Evaluate(surface, follower);
            follower.offset = place.ToFrame(point.position - place.position);
            followers.push_back(follower);
        }
        return followers;
    }

    Vector3 ToFollowerFrame(const ClothSurface& surface, const ClothGpu::Follower& follower, const Vector3& direction)
    {
        return Evaluate(surface, follower).ToFrame(direction);
    }
}
