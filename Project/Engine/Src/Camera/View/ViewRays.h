#pragma once

#include "Math/MathCore.h"

#include <cstdint>

namespace CoreEngine
{
    /// @brief 画素を通る視線の求め方（視線 = rayOrigin + 列 * rayStepX + 行 * rayStepY。奥行き 1m まで）
    struct ViewRays {
        Vector3 position{};  ///< カメラの位置
        Vector3 rayOrigin{}; ///< 左上の画素を通る視線
        Vector3 rayStepX{};  ///< 右へ 1 画素進んだときの視線の変わり方
        Vector3 rayStepY{};  ///< 下へ 1 画素進んだときの視線の変わり方

        /// @param projection 描画に使ったプロジェクション行列（ジッタを含める）
        static ViewRays Build(const Matrix4x4& viewMatrix, const Matrix4x4& projection, const Vector3& position,
            uint32_t width, uint32_t height)
        {
            // ビュー行列の列が、カメラの右・上・前の向き
            const auto& view = viewMatrix.m;
            const auto& proj = projection.m;
            const float w = static_cast<float>(width);
            const float h = static_cast<float>(height);
            const float originX = (-1.0f + 1.0f / w - proj[2][0]) / proj[0][0];
            const float originY = (1.0f - 1.0f / h - proj[2][1]) / proj[1][1];
            const float stepX = 2.0f / w / proj[0][0];
            const float stepY = -2.0f / h / proj[1][1];

            ViewRays rays;
            rays.position = position;
            rays.rayOrigin = { view[0][0] * originX + view[0][1] * originY + view[0][2],
                view[1][0] * originX + view[1][1] * originY + view[1][2],
                view[2][0] * originX + view[2][1] * originY + view[2][2] };
            rays.rayStepX = { view[0][0] * stepX, view[1][0] * stepX, view[2][0] * stepX };
            rays.rayStepY = { view[0][1] * stepY, view[1][1] * stepY, view[2][1] * stepY };
            return rays;
        }
    };
}
