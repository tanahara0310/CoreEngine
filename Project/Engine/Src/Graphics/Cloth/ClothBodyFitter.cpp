#include "pch.h"
#include "ClothBodyFitter.h"

#include "Graphics/Cloth/ClothMesh.h"
#include "Graphics/Model/ModelData.h"
#include "Graphics/Model/Skeleton/BindPoseMesh.h"
#include "Graphics/Model/Skeleton/Skeleton.h"
#include "Math/Geometry/Shapes.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <span>

namespace CoreEngine
{
    namespace
    {
        /// 先の骨（指・つま先など）を親へまとめる大きさと、途中の骨を親へまとめる大きさ（骨組みの大きさに対する比）
        constexpr float kSmallTipRatio = 0.08f;
        constexpr float kSmallMiddleRatio = 0.03f;
        /// 軸からの距離の、この割合の頂点を包む太さにする
        constexpr float kRadiusQuantile = 0.97f;
        /// 両端とみなす頂点の割合
        constexpr float kEndQuantile = 0.01f;
        /// 骨に沿ったカプセルの両端を伸ばす長さ（半径に対する比。となりの骨との間が細くならないようにする）
        constexpr float kJointOverlap = 0.5f;
        /// カプセルを合わせるのに要る頂点の数
        constexpr size_t kMinPoints = 8;

        /// @brief 大きさの順に並べたときの、割合 ratio の所の値（values を並べ替える）
        float Quantile(std::vector<float>& values, float ratio)
        {
            const auto middle = values.begin() + static_cast<ptrdiff_t>(ratio * static_cast<float>(values.size() - 1));
            std::nth_element(values.begin(), middle, values.end());
            return *middle;
        }

        float LongestSide(std::span<const Vector3> points)
        {
            BoundingBox box;
            for (const Vector3& point : points) {
                box = box.Including(point);
            }
            const Vector3 size = box.IsValid() ? box.GetSize() : Vector3{};
            return (std::max)({ size.x, size.y, size.z });
        }

        struct FittedCapsule {
            Geometry::Capsule shape;
            float volume = (std::numeric_limits<float>::max)();
        };

        /// @brief 点を、決めた向きのカプセルで包む
        FittedCapsule FitAlong(std::span<const Vector3> points, const Vector3& axis)
        {
            const Vector3 side = Normalize(
                Cross(axis, (std::abs(axis.y) < 0.9f) ? Vector3{ 0.0f, 1.0f, 0.0f } : Vector3{ 1.0f, 0.0f, 0.0f }));
            const Vector3 up = Cross(axis, side);
            std::vector<float> values(points.size());
            const auto rangeOf = [&](const Vector3& direction) {
                std::transform(points.begin(), points.end(), values.begin(),
                    [&direction](const Vector3& point) { return Dot(point, direction); });
                const float low = Quantile(values, kEndQuantile);
                return std::pair{ low, Quantile(values, 1.0f - kEndQuantile) };
            };
            const auto [low, high] = rangeOf(axis);
            const auto [sideLow, sideHigh] = rangeOf(side);
            const auto [upLow, upHigh] = rangeOf(up);
            const Vector3 center = side * ((sideLow + sideHigh) * 0.5f) + up * ((upLow + upHigh) * 0.5f);

            std::transform(points.begin(), points.end(), values.begin(), [&](const Vector3& point) {
                return Length(point - axis * Dot(point, axis) - center);
            });
            const float radius = Quantile(values, kRadiusQuantile);
            const float middle = (low + high) * 0.5f;
            const float half = (std::max)((high - low) * 0.5f - radius, 0.0f);

            constexpr float pi = std::numbers::pi_v<float>;
            FittedCapsule result;
            result.shape = { center + axis * (middle - half), center + axis * (middle + half), radius };
            result.volume = pi * radius * radius * (half * 2.0f + radius * 4.0f / 3.0f);
            return result;
        }

        /// @brief 点を、体積がいちばん小さくなる向きのカプセルで包む
        /// @param toChildren 子の骨への向き
        Geometry::Capsule Fit(std::span<const Vector3> points, std::span<const Vector3> toChildren)
        {
            constexpr Vector3 kModelAxes[] = { { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } };
            FittedCapsule best;
            for (const Vector3& axis : kModelAxes) {
                if (const FittedCapsule fitted = FitAlong(points, axis); fitted.volume < best.volume) {
                    best = fitted;
                }
            }
            bool isAlongJoint = false;
            for (const Vector3& axis : toChildren) {
                if (const FittedCapsule fitted = FitAlong(points, axis); fitted.volume <= best.volume) {
                    best = fitted;
                    isAlongJoint = true;
                }
            }
            Geometry::Capsule& shape = best.shape;
            if (const Vector3 along = shape.end - shape.start; isAlongJoint && Length(along) > shape.radius) {
                const Vector3 extra = Normalize(along) * (shape.radius * kJointOverlap);
                shape.start -= extra;
                shape.end += extra;
            }
            return shape;
        }
    }

    ClothBodyJointFrame::ClothBodyJointFrame(const Matrix4x4& joint)
        : origin(joint.GetTranslation())
        , axisX(Normalize(joint.GetAxisX()))
        , axisY(Normalize(joint.GetAxisY()))
        , axisZ(Normalize(joint.GetAxisZ()))
    {
    }

    Vector3 ClothBodyJointFrame::ToLocal(const Vector3& position) const
    {
        const Vector3 offset = position - origin;
        return { Dot(offset, axisX), Dot(offset, axisY), Dot(offset, axisZ) };
    }

    std::vector<ClothBodyCapsule> FitClothBody(const ModelData& model, const Skeleton& skeleton, const ClothShape* cloth)
    {
        const BindPoseMesh pose = MakeBindPoseMesh(model, skeleton);
        const size_t jointCount = skeleton.joints.size();

        // 頂点を、いちばん重みの大きい骨ごとに分ける
        std::vector<std::vector<Vector3>> pointsOf(jointCount);
        std::vector<bool> taken(model.vertices.size(), false);
        const auto takeTriangle = [&](const std::array<uint32_t, 3>& corners) {
            for (const uint32_t vertex : corners) {
                const int32_t joint = pose.strongestJoints[vertex];
                if (!taken[vertex] && joint >= 0) {
                    taken[vertex] = true;
                    const Vector4& position = pose.vertices[vertex].position;
                    pointsOf[static_cast<size_t>(joint)].push_back({ position.x, position.y, position.z });
                }
            }
        };
        if (cloth) {
            cloth->ForEachTriangle(model, false, takeTriangle);
        } else {
            ClothShape{}.ForEachTriangle(model, true, takeTriangle);
        }

        // 小さい骨の頂点を、先の骨から順に親へまとめる（骨は親が子より前に並んでいる）
        std::vector<Vector3> origins;
        origins.reserve(jointCount);
        for (const Matrix4x4& joint : pose.joints) {
            origins.push_back(joint.GetTranslation());
        }
        const float skeletonSize = LongestSide(origins);
        std::vector<bool> hasKeptBelow(jointCount, false);
        for (size_t i = jointCount; i-- > 0;) {
            const std::optional<int32_t>& parent = skeleton.joints[i].parent;
            std::vector<Vector3>& points = pointsOf[i];
            const float smallest = skeletonSize * (hasKeptBelow[i] ? kSmallMiddleRatio : kSmallTipRatio);
            const bool isKept = points.size() >= kMinPoints && LongestSide(points) >= smallest;
            if (!parent) {
                continue;
            }
            const size_t above = static_cast<size_t>(*parent);
            if (!isKept) {
                pointsOf[above].insert(pointsOf[above].end(), points.begin(), points.end());
                points.clear();
            }
            hasKeptBelow[above] = hasKeptBelow[above] || hasKeptBelow[i] || isKept;
        }

        std::vector<ClothBodyCapsule> capsules;
        std::vector<Vector3> toChildren;
        for (size_t i = 0; i < jointCount; ++i) {
            if (pointsOf[i].size() < kMinPoints) {
                continue;
            }
            toChildren.clear();
            for (const int32_t child : skeleton.joints[i].children) {
                const Vector3 toChild = origins[static_cast<size_t>(child)] - origins[i];
                if (Length(toChild) > skeletonSize * 1.0e-3f) {
                    toChildren.push_back(Normalize(toChild));
                }
            }
            const Geometry::Capsule shape = Fit(pointsOf[i], toChildren);
            const ClothBodyJointFrame frame(pose.joints[i]);
            capsules.push_back({ skeleton.joints[i].name, frame.ToLocal(shape.start), frame.ToLocal(shape.end), shape.radius });
        }
        return capsules;
    }
}
