#include "pch.h"
#include "ClothScheduler.h"

#include "Camera/View/ViewInfo.h"
#include "Graphics/Cloth/ClothCVars.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/Render/Culling/ModelVisibility.h"

#include <algorithm>

namespace CoreEngine
{
    namespace
    {
        /// 影が伸びる長さの見込み [m]
        constexpr float kShadowLength = 50.0f;
        /// 望遠とみなさない射影の倍率の上限（縦の画角 45 度の 1 / tan(画角 / 2)）
        constexpr float kBaseMagnification = 2.4142f;
        /// 細かい方へ戻る距離の、粗くする距離に対する比
        constexpr float kReturnRatio = 0.95f;
        /// 動ける距離を絞り始める距離の、休ませる距離に対する比
        constexpr float kFadeRatio = 0.8f;

        bool CastsShadow(const Light& light)
        {
            return light.enabled && light.castShadows && light.intensity > 0.0f;
        }

        /// @brief 箱を sweep だけ動かす間に通る所が、視錐台の完全に外側にあるか
        bool IsSweepOutside(const Frustum& frustum, const BoundingBox& box, const Vector3& sweep)
        {
            return std::any_of(frustum.planes.begin(), frustum.planes.end(), [&box, &sweep](const Plane& plane) {
                const Vector3 innermost{ plane.normal.x > 0.0f ? box.max.x : box.min.x,
                    plane.normal.y > 0.0f ? box.max.y : box.min.y, plane.normal.z > 0.0f ? box.max.z : box.min.z };
                return plane.DistanceTo(innermost) + (std::max)(Dot(plane.normal, sweep), 0.0f) < 0.0f;
            });
        }
    }

    ClothScheduler::ClothScheduler(const ViewInfo* view, const LightManager* lights) : view_(view)
    {
        if (!view_) {
            return;
        }
        magnification_ = (std::max)(view_->projection.m[1][1] / kBaseMagnification, 1.0f);
        if (!lights || !ClothCVars::RestOffscreen.Get()) {
            return;
        }
        for (uint32_t i = 0; i < lights->GetLightCount(LightType::Directional); ++i) {
            const Light* const light = lights->GetDirectionalLight(i);
            if (light && CastsShadow(*light) && Length(light->direction) > 0.0f) {
                shadowSweeps_.push_back(Normalize(light->direction) * kShadowLength);
            }
        }
        lights->ForEachLocalLight([this](LightType, uint32_t, LightHandle, const Light& light) {
            const Vector3 half{ light.range, light.range, light.range };
            if (CastsShadow(light)
                && !view_->frustum.IsOutside(BoundingBox(light.position - half, light.position + half))) {
                localLights_.push_back({ light.position, light.range });
            }
        });
    }

    ClothRate ClothScheduler::Select(const BoundingBox& bounds, bool restsOffscreen, ClothRate previous) const
    {
        if (!view_ || !bounds.IsValid()) {
            return ClothRate::Full;
        }
        const float distance = GetViewDistance(bounds);
        const auto isBeyond = [distance, previous](float limit, ClothRate coarse) {
            return limit > 0.0f && distance > limit * (previous <= coarse ? kReturnRatio : 1.0f);
        };
        if (isBeyond(ClothCVars::UpdateDistance.Get(), ClothRate::Rest)) {
            return ClothRate::Rest;
        }
        if (restsOffscreen && ClothCVars::RestOffscreen.Get() && !IsSeen(bounds)) {
            return ClothRate::Rest;
        }
        return isBeyond(ClothCVars::HalfRateDistance.Get(), ClothRate::Half) ? ClothRate::Half : ClothRate::Full;
    }

    float ClothScheduler::GetMotionScale(const BoundingBox& bounds) const
    {
        const float limit = ClothCVars::UpdateDistance.Get();
        if (!view_ || !bounds.IsValid() || limit <= 0.0f) {
            return 1.0f;
        }
        return std::clamp((1.0f - GetViewDistance(bounds) / limit) / (1.0f - kFadeRatio), 0.0f, 1.0f);
    }

    float ClothScheduler::GetViewDistance(const BoundingBox& bounds) const
    {
        const Vector3 closest{ std::clamp(view_->position.x, bounds.min.x, bounds.max.x),
            std::clamp(view_->position.y, bounds.min.y, bounds.max.y),
            std::clamp(view_->position.z, bounds.min.z, bounds.max.z) };
        return Distance(closest, view_->position) / magnification_;
    }

    bool ClothScheduler::IsSeen(const BoundingBox& bounds) const
    {
        if (ModelVisibility::IsModelInView(view_->frustum, bounds)) {
            return true;
        }
        if (std::any_of(shadowSweeps_.begin(), shadowSweeps_.end(), [this, &bounds](const Vector3& sweep) {
                return !IsSweepOutside(view_->frustum, bounds, sweep);
            })) {
            return true;
        }
        return std::any_of(localLights_.begin(), localLights_.end(), [&bounds](const LightReach& light) {
            const Vector3 closest{ std::clamp(light.center.x, bounds.min.x, bounds.max.x),
                std::clamp(light.center.y, bounds.min.y, bounds.max.y),
                std::clamp(light.center.z, bounds.min.z, bounds.max.z) };
            return Distance(closest, light.center) < light.radius;
        });
    }
}
