#include "pch.h"
#include "DecalPlacement.h"

#include <algorithm>
#include <cmath>

namespace CoreEngine
{
    namespace
    {
        constexpr float kLyingNormalY = 0.7f;  ///< 面の向きの上下の成分がこれより大きければ、寝た面とみなす
        constexpr float kMinLength = 1.0e-3f;  ///< これより短い向きは使わない
        constexpr float kVisibleDistance = 100.0f; ///< 1m の箱の見える距離 [m]

        /// @brief 面に沿わせた向き（短すぎれば fallback）
        Vector3 AlongSurface(const Vector3& direction, const Vector3& normal, const Vector3& fallback)
        {
            const Vector3 flat = direction - normal * Dot(direction, normal);
            return Length(flat) > kMinLength ? Normalize(flat) : fallback;
        }
    }

    Matrix4x4 MakeDecalMatrix(const Vector3& position, const Vector3& normal, const Vector3& right, float rotation)
    {
        const Vector3 surfaceNormal = Length(normal) > kMinLength ? Normalize(normal) : Vector3{ 0.0f, 1.0f, 0.0f };
        const Vector3 forward = -surfaceNormal;
        Vector3 axisX;
        if (std::abs(surfaceNormal.y) < kLyingNormalY) {
            axisX = Normalize(Cross(Vector3{ 0.0f, 1.0f, 0.0f }, forward));
        } else {
            // 右がちょうど面と垂直なら、面に沿ったほかの向きを使う
            const Vector3 spare = Normalize(Cross(Vector3{ 0.0f, 0.0f, 1.0f }, forward));
            axisX = AlongSurface(right, surfaceNormal, spare);
        }
        const Vector3 axisY = Cross(forward, axisX);

        const float c = std::cos(rotation);
        const float s = std::sin(rotation);
        const Vector3 rows[] = { axisX * c + axisY * s, axisY * c - axisX * s, forward, position };
        Matrix4x4 matrix{};
        for (int row = 0; row < 4; ++row) {
            matrix.m[row][0] = rows[row].x;
            matrix.m[row][1] = rows[row].y;
            matrix.m[row][2] = rows[row].z;
            matrix.m[row][3] = row == 3 ? 1.0f : 0.0f;
        }
        return matrix;
    }

    Vector3 ScaleDecalSize(const Vector3& placeSize, float scale)
    {
        return { placeSize.x * scale, placeSize.y * scale, placeSize.z * (std::max)(scale, 1.0f) };
    }

    float GetDecalVisibleDistance(const Vector3& size)
    {
        return kVisibleDistance * (std::max)({ size.x, size.y, 1.0f });
    }
}
