#include "pch.h"
#include "WaterSurfaceMeshGenerator.h"

#include "Graphics/Primitive/NestedGridMesh.h"
#include "Graphics/Primitive/PlaneMeshGenerator.h"

#include <algorithm>
#include <cstdio>

namespace CoreEngine
{
    WaterSurfaceMeshGenerator::WaterSurfaceMeshGenerator(float size, uint32_t subdivisions, uint32_t ringCount)
        : size_(size), subdivisions_(subdivisions), ringCount_((std::min)(ringCount, kMaxRingCount))
    {
    }

    ModelData WaterSurfaceMeshGenerator::Generate() const
    {
        ModelData data = PlaneMeshGenerator(size_, size_, subdivisions_, subdivisions_).Generate();

        // 岸の格子（位置は頂点シェーダが決める）
        NestedGridMesh::AppendGrid(data, kShoreSubdivisions, 0.0f, 0, 0);

        // 輪（内側の段が描くマスを抜く）
        for (uint32_t ring = 1; ring <= ringCount_; ++ring) {
            NestedGridMesh::AppendGrid(data, kShoreSubdivisions, static_cast<float>(ring), kRingHoleBeginCell, kRingHoleEndCell);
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
