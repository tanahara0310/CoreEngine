#include "pch.h"
#include "ClothSheetMeshGenerator.h"

#include "Graphics/Primitive/PrimitiveMeshUtil.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace CoreEngine
{
    namespace
    {
        uint32_t CountDivisions(float length, float spacing)
        {
            const float count = std::round(length / (std::max)(spacing, 0.001f));
            return static_cast<uint32_t>(
                std::clamp(count, 1.0f, static_cast<float>(ClothSheetMeshGenerator::kMaxDivisions)));
        }
    }

    ClothSheetMeshGenerator::ClothSheetMeshGenerator(float width, float height, float spacing)
        : width_((std::max)(width, 0.01f))
        , height_((std::max)(height, 0.01f))
        , columns_(CountDivisions(width_, spacing))
        , rows_(CountDivisions(height_, spacing))
    {
    }

    ModelData ClothSheetMeshGenerator::Generate() const
    {
        ModelData data;
        const uint32_t stride = columns_ + 1;
        data.vertices.reserve(size_t(stride) * (rows_ + 1));
        for (uint32_t row = 0; row <= rows_; ++row) {
            const float v = static_cast<float>(row) / static_cast<float>(rows_);
            for (uint32_t column = 0; column <= columns_; ++column) {
                const float u = static_cast<float>(column) / static_cast<float>(columns_);
                data.vertices.push_back(PrimitiveMeshUtil::MakeVertex(
                    { (u - 0.5f) * width_, (0.5f - v) * height_, 0.0f, 1.0f },
                    { u, v }, { 0.0f, 0.0f, -1.0f }, { 1.0f, 0.0f, 0.0f }));
            }
        }

        data.indices.reserve(size_t(columns_) * rows_ * 6);
        for (uint32_t row = 0; row < rows_; ++row) {
            for (uint32_t column = 0; column < columns_; ++column) {
                const uint32_t topLeft = row * stride + column;
                const uint32_t bottomLeft = topLeft + stride;
                PrimitiveMeshUtil::PushTriangle(data, topLeft, topLeft + 1, bottomLeft);
                PrimitiveMeshUtil::PushTriangle(data, topLeft + 1, bottomLeft + 1, bottomLeft);
            }
        }

        PrimitiveMeshUtil::FinishSingleMesh(data, "ClothSheet");
        return data;
    }

    std::string ClothSheetMeshGenerator::GetCacheKey() const
    {
        return std::format("Primitive::ClothSheet_{:.3f}_{:.3f}_{}_{}", width_, height_, columns_, rows_);
    }
}
