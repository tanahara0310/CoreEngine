#include "pch.h"
#include "NestedGridMesh.h"

#include <cmath>
#include <vector>

namespace CoreEngine::NestedGridMesh
{
    void AppendGrid(ModelData& data, uint32_t cells, float level, uint32_t holeBegin, uint32_t holeEnd)
    {
        const uint32_t verts = cells + 1;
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

    float SnapRingOrigin(float center, float ringSize, float ringCell)
    {
        const float snap = 2.0f * ringCell;
        return std::floor((center - 0.5f * ringSize) / snap) * snap;
    }
}
