#pragma once

#include "Graphics/Cloth/ClothGpuTypes.h"
#include "Math/Vector/Vector3.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace CoreEngine
{
    /// @brief 粗い布の面（最初の形。大きさは [m]）
    struct ClothSurface {
        std::span<const Vector3> positions; ///< 粒子ごとの位置
        std::span<const Vector3> normals;   ///< 粒子ごとの法線（長さ 1）
        std::span<const std::array<uint32_t, 3>> triangles;
    };

    /// @brief 面に付いて行かせる点
    struct ClothFollowerPoint {
        Vector3 position{};
        uint32_t owner = 0; ///< 受け持つ粒子（この粒子のまわりの三角形から、付く面を選ぶ）
    };

    /// @brief 点ごとに、付く三角形と、面からのずれを決める
    /// @return points と同じ並び（modelVertex・normal・tangent は入れない）
    std::vector<ClothGpu::Follower> AttachToCloth(const ClothSurface& surface, std::span<const ClothFollowerPoint> points);

    /// @brief 付いた面の枠で見た向き
    /// @param follower AttachToCloth で作ったもの
    Vector3 ToFollowerFrame(const ClothSurface& surface, const ClothGpu::Follower& follower, const Vector3& direction);
}
