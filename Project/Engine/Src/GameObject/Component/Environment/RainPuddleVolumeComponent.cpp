#include "pch.h"
#include "RainPuddleVolumeComponent.h"

#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/Component/Transform/TransformComponent.h"
#include "GameObject/GameObject.h"

REFLECT_DEFINE_BEGIN(CoreEngine::RainPuddleVolumeComponent, "水たまりの範囲")
    REFLECT_ACCESSOR("size", "大きさ", GetSize, SetSize,
        p.range = Speed(0.05f), p.tooltip = "箱の幅・高さ・奥行き [m]。箱の中の地面だけ、水たまりの量が変わる")
    REFLECT_ACCESSOR("amount", "水たまりの量", GetAmount, SetAmount,
        p.range = Range(0.0f, 2.0f),
        p.tooltip = "「雨」の水たまりの量に掛ける倍率。0 なら水たまりができず、2 なら倍の広さになる")
REFLECT_DEFINE_END()
REFLECT_REGISTER(CoreEngine::RainPuddleVolumeComponent)
COMPONENT_REGISTER(CoreEngine::RainPuddleVolumeComponent)

namespace CoreEngine
{
    void RainPuddleVolumeComponent::Awake()
    {
        if (GameObject* const owner = GetOwner()) {
            transform_ = owner->GetOrAddComponent<TransformComponent>();
        }
    }

    void RainPuddleVolumeComponent::OnEnable()
    {
        active_.push_back(this);
    }

    void RainPuddleVolumeComponent::OnDisable()
    {
        std::erase(active_, this);
    }

    bool RainPuddleVolumeComponent::RequiresComponent(const IComponent& other) const
    {
        return &other == static_cast<const IComponent*>(transform_);
    }

    RainPuddleVolumeComponent::Box RainPuddleVolumeComponent::GetBox() const
    {
        if (!transform_) {
            return {};
        }
        const Matrix4x4 world = transform_->Get().GetWorldMatrix();
        return { .center = world.GetTranslation(), .halfX = world.GetAxisX() * (0.5f * size_.x),
            .halfY = world.GetAxisY() * (0.5f * size_.y), .halfZ = world.GetAxisZ() * (0.5f * size_.z) };
    }

    void RainPuddleVolumeComponent::SetSize(const Vector3& size)
    {
        size_ = { (std::max)(size.x, 0.0f), (std::max)(size.y, 0.0f), (std::max)(size.z, 0.0f) };
    }
}
