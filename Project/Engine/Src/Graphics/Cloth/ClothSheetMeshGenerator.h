#pragma once

#include "Graphics/Primitive/IPrimitiveMeshGenerator.h"

#include <cstdint>

namespace CoreEngine
{
    /// @brief 縦に立てた四角い布の形を作る
    /// @details 中心が原点の XY の格子。表は -Z の向き、画像の左上は -X・+Y の角。
    class ClothSheetMeshGenerator final : public IPrimitiveMeshGenerator {
    public:
        /// @brief 1 辺を分けるマスの数の上限
        static constexpr uint32_t kMaxDivisions = 250;

        /// @param width 横の長さ [m]
        /// @param height 縦の長さ [m]
        /// @param spacing 頂点の間隔 [m]（辺の長さをちょうど分けられるよう、近い値に直す）
        ClothSheetMeshGenerator(float width, float height, float spacing);

        ModelData Generate() const override;
        std::string GetCacheKey() const override;
        const char* GetDisplayName() const override { return "四角い布"; }
        bool UseLod() const override { return false; }

    private:
        float width_;
        float height_;
        uint32_t columns_;
        uint32_t rows_;
    };
}
