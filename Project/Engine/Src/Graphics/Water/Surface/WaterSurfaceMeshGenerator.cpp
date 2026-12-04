#include "pch.h"
#include "WaterSurfaceMeshGenerator.h"

#include "Graphics/Primitive/PlaneMeshGenerator.h"

#include <algorithm>
#include <cstdio>
#include <vector>

namespace CoreEngine
{
    namespace
    {
        /// @brief kShoreSubdivisions 四方の格子を足す（頂点は原点に置き、animData に (u, v, 1, level) を入れる）
        /// @param holeBegin・holeEnd 描かないマスの範囲 [holeBegin, holeEnd)（X・Z とも。空なら全部描く）
        void AppendGrid(ModelData& data, float level, uint32_t holeBegin, uint32_t holeEnd)
        {
            constexpr uint32_t cells = WaterSurfaceMeshGenerator::kShoreSubdivisions;
            constexpr uint32_t verts = cells + 1;
            const auto inHole = [holeBegin, holeEnd](uint32_t x, uint32_t z) {
                return x >= holeBegin && x < holeEnd && z >= holeBegin && z < holeEnd;
            };
            // 描くマスに接する頂点だけを足す（頂点の番号は描く頂点だけで振り直す）
            const auto usedVertex = [&](uint32_t x, uint32_t z) {
                for (uint32_t dz = 0; dz < 2; ++dz) {
                    for (uint32_t dx = 0; dx < 2; ++dx) {
                        if (x + dx < 1 || z + dz < 1) {
                            continue;
                        }
                        const uint32_t cx = x + dx - 1;
                        const uint32_t cz = z + dz - 1;
                        if (cx < cells && cz < cells && !inHole(cx, cz)) {
                            return true;
                        }
                    }
                }
                return false;
            };

            std::vector<uint32_t> remap(static_cast<size_t>(verts) * verts, UINT32_MAX);
            for (uint32_t z = 0; z < verts; ++z) {
                for (uint32_t x = 0; x < verts; ++x) {
                    if (!usedVertex(x, z)) {
                        continue;
                    }
                    remap[static_cast<size_t>(z) * verts + x] = static_cast<uint32_t>(data.vertices.size());
                    VertexData vertex{};
                    vertex.position = { 0.0f, 0.0f, 0.0f, 1.0f };
                    vertex.normal = { 0.0f, 1.0f, 0.0f };
                    vertex.tangent = { 1.0f, 0.0f, 0.0f };
                    vertex.animData = {
                        static_cast<float>(x) / cells,
                        static_cast<float>(z) / cells,
                        1.0f,
                        level };
                    data.vertices.push_back(vertex);
                }
            }

            // 粗い格子と同じ並びの三角形（各マスの対角は (1,0)-(0,1)）
            for (uint32_t z = 0; z < cells; ++z) {
                for (uint32_t x = 0; x < cells; ++x) {
                    if (inHole(x, z)) {
                        continue;
                    }
                    const size_t row = static_cast<size_t>(z) * verts;
                    const uint32_t topLeft = remap[row + x];
                    const uint32_t topRight = remap[row + x + 1];
                    const uint32_t bottomLeft = remap[row + verts + x];
                    const uint32_t bottomRight = remap[row + verts + x + 1];

                    data.indices.push_back(static_cast<int32_t>(topLeft));
                    data.indices.push_back(static_cast<int32_t>(bottomLeft));
                    data.indices.push_back(static_cast<int32_t>(topRight));

                    data.indices.push_back(static_cast<int32_t>(topRight));
                    data.indices.push_back(static_cast<int32_t>(bottomLeft));
                    data.indices.push_back(static_cast<int32_t>(bottomRight));
                }
            }
        }
    }

    WaterSurfaceMeshGenerator::WaterSurfaceMeshGenerator(float size, uint32_t subdivisions, uint32_t ringCount)
        : size_(size), subdivisions_(subdivisions), ringCount_((std::min)(ringCount, kMaxRingCount))
    {
    }

    ModelData WaterSurfaceMeshGenerator::Generate() const
    {
        ModelData data = PlaneMeshGenerator(size_, size_, subdivisions_, subdivisions_).Generate();

        // 岸の格子（位置は頂点シェーダが決める）
        AppendGrid(data, 0.0f, 0, 0);

        // 輪（内側の段が描くマスを抜く）
        for (uint32_t ring = 1; ring <= ringCount_; ++ring) {
            AppendGrid(data, static_cast<float>(ring), kRingHoleBeginCell, kRingHoleEndCell);
        }

        // 1 回の描画で全部の格子を描く
        data.subMeshes.front().name = "WaterSurface";
        data.subMeshes.front().indexCount = static_cast<uint32_t>(data.indices.size());
        return data;
    }

    std::string WaterSurfaceMeshGenerator::GetCacheKey() const
    {
        char buf[128];
        snprintf(buf, sizeof(buf), "Primitive::WaterSurface_%.2f_%u_%u_%u",
                 size_, subdivisions_, kShoreSubdivisions, ringCount_);
        return buf;
    }
}
