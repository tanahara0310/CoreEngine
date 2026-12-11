#include "pch.h"
#include "ScatterCollisionMesh.h"

#include "Graphics/Model/ModelData.h"
#include "Math/MathCore.h"
#include "externals/meshoptimizer/src/meshoptimizer.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <unordered_map>

namespace CoreEngine
{
    namespace
    {
        /// @brief 幹の太さを測る、下からの高さの割合
        constexpr float kTrunkBand = 0.08f;
        /// @brief カプセルの周りの分け数
        constexpr uint32_t kCapsuleSegments = 8;
        /// @brief カプセルの半球の輪の数
        constexpr uint32_t kCapsuleRings = 1;
        /// @brief 形のままの三角形を減らすときに許す誤差（モデルの大きさに対する割合）
        constexpr float kMeshSimplifyError = 0.05f;
        /// @brief カプセルの半径の下限 [m]
        constexpr float kMinCapsuleRadius = 0.05f;

        void BuildBox(const BoundingBox& bounds, ScatterCollisionTemplate& out)
        {
            const Vector3 center = (bounds.min + bounds.max) * 0.5f;
            for (uint32_t i = 0; i < 8; ++i) {
                const Vector3 corner = { (i & 1) ? bounds.max.x : bounds.min.x, (i & 2) ? bounds.max.y : bounds.min.y,
                    (i & 4) ? bounds.max.z : bounds.min.z };
                out.positions.push_back(corner);
                out.normals.push_back(Normalize(corner - center));
            }
            // 面ごとに 4 隅（ビットの並び）を 2 枚の三角形にする。表の向きは法線で決まる
            constexpr uint32_t kFaces[6][4] = {
                { 0, 2, 6, 4 }, { 1, 3, 7, 5 }, { 0, 1, 5, 4 }, { 2, 3, 7, 6 }, { 0, 1, 3, 2 }, { 4, 5, 7, 6 } };
            for (const auto& face : kFaces) {
                out.indices.insert(out.indices.end(), { face[0], face[1], face[2], face[0], face[2], face[3] });
            }
        }

        void BuildCapsule(const ModelData& data, const BoundingBox& bounds, ScatterCollisionTemplate& out)
        {
            const float height = bounds.max.y - bounds.min.y;
            const float bandTop = bounds.min.y + height * kTrunkBand;

            // 下の方の頂点の中心と、そこからの横の広がりを幹とみなす
            float sumX = 0.0f;
            float sumZ = 0.0f;
            uint32_t count = 0;
            for (const VertexData& vertex : data.vertices) {
                if (vertex.position.y <= bandTop) {
                    sumX += vertex.position.x;
                    sumZ += vertex.position.z;
                    ++count;
                }
            }
            const Vector3 boundsCenter = (bounds.min + bounds.max) * 0.5f;
            const float centerX = count > 0 ? sumX / static_cast<float>(count) : boundsCenter.x;
            const float centerZ = count > 0 ? sumZ / static_cast<float>(count) : boundsCenter.z;
            float radius = 0.0f;
            for (const VertexData& vertex : data.vertices) {
                if (vertex.position.y <= bandTop) {
                    const float dx = vertex.position.x - centerX;
                    const float dz = vertex.position.z - centerZ;
                    radius = (std::max)(radius, std::sqrt(dx * dx + dz * dz));
                }
            }
            const float maxRadius = (std::max)(bounds.max.x - bounds.min.x, bounds.max.z - bounds.min.z) * 0.5f;
            radius = std::clamp(radius, (std::min)(kMinCapsuleRadius, maxRadius), (std::max)(maxRadius, kMinCapsuleRadius));

            float bottom = bounds.min.y + radius;
            float top = bounds.max.y - radius;
            if (top < bottom) {
                bottom = top = boundsCenter.y;
            }

            // 上の極・上の半球の輪・下の半球の輪・下の極の順に頂点を並べる
            const auto pushVertex = [&](float x, float y, float z, const Vector3& normal) {
                out.positions.push_back({ centerX + x, y, centerZ + z });
                out.normals.push_back(normal);
            };
            pushVertex(0.0f, top + radius, 0.0f, { 0.0f, 1.0f, 0.0f });
            for (uint32_t half = 0; half < 2; ++half) {
                for (uint32_t k = 0; k < kCapsuleRings; ++k) {
                    const uint32_t ring = half == 0 ? k + 1 : kCapsuleRings - k;
                    const float phi = static_cast<float>(ring) / static_cast<float>(kCapsuleRings) * std::numbers::pi_v<float> * 0.5f;
                    const float ringRadius = radius * std::sin(phi);
                    const float up = std::cos(phi) * (half == 0 ? 1.0f : -1.0f);
                    const float y = (half == 0 ? top : bottom) + radius * up;
                    for (uint32_t s = 0; s < kCapsuleSegments; ++s) {
                        const float theta = static_cast<float>(s) / static_cast<float>(kCapsuleSegments) * std::numbers::pi_v<float> * 2.0f;
                        const float c = std::cos(theta);
                        const float sn = std::sin(theta);
                        pushVertex(ringRadius * c, y, ringRadius * sn, Normalize(Vector3{ std::sin(phi) * c, up, std::sin(phi) * sn }));
                    }
                }
            }
            pushVertex(0.0f, bottom - radius, 0.0f, { 0.0f, -1.0f, 0.0f });

            const uint32_t ringCount = kCapsuleRings * 2;
            const uint32_t bottomPole = 1 + ringCount * kCapsuleSegments;
            const auto ringVertex = [&](uint32_t ring, uint32_t s) { return 1 + ring * kCapsuleSegments + s % kCapsuleSegments; };
            for (uint32_t s = 0; s < kCapsuleSegments; ++s) {
                out.indices.insert(out.indices.end(), { 0u, ringVertex(0, s), ringVertex(0, s + 1) });
                for (uint32_t ring = 0; ring + 1 < ringCount; ++ring) {
                    const uint32_t a = ringVertex(ring, s);
                    const uint32_t b = ringVertex(ring, s + 1);
                    const uint32_t c = ringVertex(ring + 1, s);
                    const uint32_t d = ringVertex(ring + 1, s + 1);
                    out.indices.insert(out.indices.end(), { a, c, b, b, c, d });
                }
                out.indices.insert(out.indices.end(), { bottomPole, ringVertex(ringCount - 1, s + 1), ringVertex(ringCount - 1, s) });
            }
        }

        void BuildMesh(const ModelData& data, ScatterCollisionTemplate& out)
        {
            uint32_t lod = 0;
            for (const SubMeshData& subMesh : data.subMeshes) {
                lod = (std::max)(lod, subMesh.lodCount - 1);
            }
            std::unordered_map<int32_t, uint32_t> remap;
            const auto appendRange = [&](uint32_t start, uint32_t count) {
                const uint32_t indexCount = static_cast<uint32_t>(data.indices.size());
                const uint32_t end = (std::min)(start + count, indexCount);
                for (uint32_t i = (std::min)(start, indexCount); i < end; ++i) {
                    const int32_t source = data.indices[i];
                    if (source < 0 || static_cast<size_t>(source) >= data.vertices.size()) {
                        continue;
                    }
                    auto [it, inserted] = remap.try_emplace(source, static_cast<uint32_t>(out.positions.size()));
                    if (inserted) {
                        const VertexData& vertex = data.vertices[source];
                        out.positions.push_back({ vertex.position.x, vertex.position.y, vertex.position.z });
                        out.normals.push_back(vertex.normal);
                    }
                    out.indices.push_back(it->second);
                }
                out.indices.resize(out.indices.size() / 3 * 3);
            };
            if (data.subMeshes.empty()) {
                appendRange(0, static_cast<uint32_t>(data.indices.size()));
            }
            for (const SubMeshData& subMesh : data.subMeshes) {
                const SubMeshLodRange& range = subMesh.GetLod(lod);
                appendRange(range.startIndex, range.indexCount);
            }
            if (out.indices.size() <= static_cast<size_t>(kScatterCollisionMaxTriangles) * 3) {
                return;
            }

            // 上限を超えたら、形を保って減らし、足りなければ粗く固めて減らす
            const size_t target = static_cast<size_t>(kScatterCollisionMaxTriangles) * 3;
            std::vector<uint32_t> reduced(out.indices.size());
            size_t count = meshopt_simplify(reduced.data(), out.indices.data(), out.indices.size(),
                &out.positions[0].x, out.positions.size(), sizeof(Vector3), target, kMeshSimplifyError, 0, nullptr);
            if (count > target) {
                count = meshopt_simplifySloppy(reduced.data(), out.indices.data(), out.indices.size(),
                    &out.positions[0].x, out.positions.size(), sizeof(Vector3), nullptr, target, 1.0f, nullptr);
            }
            reduced.resize(count);

            // 使う頂点だけを残す
            std::vector<uint32_t> used(out.positions.size(), UINT32_MAX);
            ScatterCollisionTemplate compact;
            for (const uint32_t index : reduced) {
                if (used[index] == UINT32_MAX) {
                    used[index] = static_cast<uint32_t>(compact.positions.size());
                    compact.positions.push_back(out.positions[index]);
                    compact.normals.push_back(out.normals[index]);
                }
                compact.indices.push_back(used[index]);
            }
            out = std::move(compact);
        }
    }

    ScatterCollisionTemplate BuildScatterCollisionTemplate(const ModelData& data, const BoundingBox& bounds,
        ScatterCollision kind)
    {
        ScatterCollisionTemplate shape;
        if (!bounds.IsValid()) {
            return shape;
        }
        switch (kind) {
        case ScatterCollision::Capsule:
            BuildCapsule(data, bounds, shape);
            break;
        case ScatterCollision::Box:
            BuildBox(bounds, shape);
            break;
        case ScatterCollision::Mesh:
            BuildMesh(data, shape);
            break;
        default:
            break;
        }
        return shape;
    }

    void AppendScatterCollision(Geometry::TriangleMeshInput& out, const ScatterCollisionTemplate& shape,
        const Matrix4x4& world, const Vector3& origin)
    {
        using MathCore::CoordinateTransform::TransformCoord;
        using MathCore::CoordinateTransform::TransformNormal;
        const uint32_t base = static_cast<uint32_t>(out.positions.size());
        out.positions.reserve(out.positions.size() + shape.positions.size());
        out.normals.reserve(out.normals.size() + shape.normals.size());
        for (size_t i = 0; i < shape.positions.size(); ++i) {
            out.positions.push_back(TransformCoord(shape.positions[i], world) - origin);
            out.normals.push_back(Normalize(TransformNormal(shape.normals[i], world)));
        }
        out.indices.reserve(out.indices.size() + shape.indices.size());
        for (const uint32_t index : shape.indices) {
            out.indices.push_back(base + index);
        }
    }
}
