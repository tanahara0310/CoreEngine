#include "pch.h"
#include "TerrainChunkMeshGenerator.h"

#include "Graphics/Primitive/PrimitiveMeshUtil.h"
#include "externals/meshoptimizer/src/meshoptimizer.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace CoreEngine
{
    TerrainChunkMeshGenerator::TerrainChunkMeshGenerator(std::shared_ptr<const ModelData> mesh, std::string cacheKey)
        : mesh_(std::move(mesh)), cacheKey_(std::move(cacheKey))
    {
    }

    ModelData TerrainChunkMeshGenerator::Generate() const
    {
        if (mesh_) {
            return *mesh_;
        }
        ModelData data;
        PrimitiveMeshUtil::FinishSingleMesh(data, "TerrainChunk");
        return data;
    }

    ModelData TerrainChunkMeshGenerator::Build(const TerrainHeightfield& field, uint32_t chunkX, uint32_t chunkZ,
        uint32_t chunkCells, float maxError)
    {
        ModelData data;
        if (!field.IsValid()) {
            PrimitiveMeshUtil::FinishSingleMesh(data, "TerrainChunk");
            return data;
        }
        chunkCells = (std::max)(chunkCells, 1u);
        maxError = (std::max)(maxError, 0.0f);
        const uint32_t last = field.resolution - 1;
        const uint32_t x0 = (std::min)(chunkX * chunkCells, last);
        const uint32_t z0 = (std::min)(chunkZ * chunkCells, last);
        const uint32_t x1 = (std::min)(x0 + chunkCells, last);
        const uint32_t z1 = (std::min)(z0 + chunkCells, last);
        const uint32_t vertsX = x1 - x0 + 1;
        const uint32_t vertsZ = z1 - z0 + 1;

        // 高さの図のサンプルをそのまま頂点にした格子
        std::vector<VertexData> grid;
        grid.reserve(static_cast<size_t>(vertsX) * vertsZ);
        // UV は地表の色の図の画素の中心（高さの図と同じサンプル数）
        const float invResolution = 1.0f / static_cast<float>(field.resolution);
        for (uint32_t z = z0; z <= z1; ++z) {
            for (uint32_t x = x0; x <= x1; ++x) {
                const int32_t ix = static_cast<int32_t>(x);
                const int32_t iz = static_cast<int32_t>(z);
                const float dx = field.HeightAt(ix - 1, iz) - field.HeightAt(ix + 1, iz);
                const float dz = field.HeightAt(ix, iz - 1) - field.HeightAt(ix, iz + 1);
                const float length = std::sqrt(dx * dx + 4.0f * field.spacing * field.spacing + dz * dz);
                grid.push_back(PrimitiveMeshUtil::MakeVertex(
                    { static_cast<float>(x) * field.spacing, field.HeightAt(ix, iz), static_cast<float>(z) * field.spacing, 1.0f },
                    { (static_cast<float>(x) + 0.5f) * invResolution, (static_cast<float>(z) + 0.5f) * invResolution },
                    { dx / length, 2.0f * field.spacing / length, dz / length },
                    { 1.0f, 0.0f, 0.0f }));
            }
        }

        std::vector<uint32_t> gridIndices;
        gridIndices.reserve(static_cast<size_t>(vertsX - 1) * (vertsZ - 1) * 6);
        for (uint32_t z = 0; z + 1 < vertsZ; ++z) {
            for (uint32_t x = 0; x + 1 < vertsX; ++x) {
                const uint32_t topLeft = z * vertsX + x;
                const uint32_t topRight = topLeft + 1;
                const uint32_t bottomLeft = topLeft + vertsX;
                const uint32_t bottomRight = bottomLeft + 1;
                gridIndices.insert(gridIndices.end(), { topLeft, bottomLeft, topRight, topRight, bottomLeft, bottomRight });
            }
        }

        // 形のずれが maxError [m] に収まる所まで三角形を減らす（縁の頂点は動かさない）
        std::vector<uint32_t> simplified(gridIndices.size());
        const size_t simplifiedCount = meshopt_simplify(
            simplified.data(), gridIndices.data(), gridIndices.size(),
            &grid[0].position.x, grid.size(), sizeof(VertexData),
            0, maxError, meshopt_SimplifyLockBorder | meshopt_SimplifyErrorAbsolute, nullptr);
        if (simplifiedCount == 0) {
            simplified = gridIndices;
        } else {
            simplified.resize(simplifiedCount);
        }

        // 使う頂点だけを詰めて並べ直す
        std::vector<uint32_t> remap(grid.size(), UINT32_MAX);
        data.vertices.reserve(grid.size() / 4);
        for (uint32_t& index : simplified) {
            if (remap[index] == UINT32_MAX) {
                remap[index] = static_cast<uint32_t>(data.vertices.size());
                data.vertices.push_back(grid[index]);
            }
            index = remap[index];
        }
        for (size_t i = 0; i + 2 < simplified.size(); i += 3) {
            PrimitiveMeshUtil::PushTriangle(data, simplified[i], simplified[i + 1], simplified[i + 2]);
        }
        PrimitiveMeshUtil::FinishSingleMesh(data, "TerrainChunk");
        return data;
    }
}
