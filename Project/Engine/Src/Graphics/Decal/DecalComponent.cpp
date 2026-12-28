#include "pch.h"
#include "DecalComponent.h"

#include "EngineSystem/EngineSystem.h"
#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/Component/Transform/TransformComponent.h"
#include "GameObject/GameObject.h"
#include "Graphics/Decal/DecalLibrary.h"
#include "Graphics/Decal/DecalRenderer.h"
#include "Graphics/Render/RenderDomainContext.h"

REFLECT_DEFINE_BEGIN(CoreEngine::DecalComponent, "デカール")
    REFLECT_ASSET_REF(decal_, "デカール")
    REFLECT_ACCESSOR("size", "大きさ", GetSize, SetSize,
        p.range = Speed(0.01f),
        p.tooltip = "箱の幅・高さ・奥行き [m]。箱の中に入っている面へ、オブジェクトの前（青い矢印）の向きに貼る。"
            "奥行きを厚くすると、うしろにある別の面にも付く")
    REFLECT_ACCESSOR("color", "色", GetColor, SetColor,
        p.type = ::CoreEngine::Reflection::PropertyType::Color, p.tooltip = "この 1 枚だけの色。見た目の色に掛ける。不透明度は濃さに掛かる")
    REFLECT_ACCESSOR("opacity", "濃さ", GetOpacity, SetOpacity, p.range = Range(0.0f, 1.0f))
    REFLECT_ACCESSOR("order", "重ねる順", GetOrder, SetOrder,
        p.tooltip = "大きいほど上に重なる。同じ数なら、後に作った方が上")
    REFLECT_ACCESSOR("cell", "絵の番号", GetCell, SetCell,
        p.tooltip = "1 枚の画像に何種類かの絵を並べたデカールで、どの絵を使うか。左上が 0 で、右へ数える")
    REFLECT_ACCESSOR("visibleDistance", "見える距離", GetVisibleDistance, SetVisibleDistance,
        p.range = Speed(1.0f), p.tooltip = "カメラからこの距離で消える [m]。手前の 2 割で薄くする")
REFLECT_DEFINE_END()
REFLECT_REGISTER(CoreEngine::DecalComponent)
COMPONENT_REGISTER(CoreEngine::DecalComponent)

namespace CoreEngine
{
    void DecalComponent::Awake()
    {
        if (GameObject* const owner = GetOwner()) {
            transform_ = owner->GetOrAddComponent<TransformComponent>();
        }
        LoadDecal();
    }

    void DecalComponent::OnEnable()
    {
        active_.push_back(this);
        GameObject* const owner = GetOwner();
        EngineSystem* const engine = owner ? owner->GetEngineSystem() : nullptr;
        if (RenderDomainContext* const domain = engine ? engine->GetRenderDomainContext() : nullptr) {
            domain->EnsureDecalInitialized();
        }
    }

    void DecalComponent::OnDisable()
    {
        std::erase(active_, this);
    }

    void DecalComponent::OnPropertyChanged(const Reflection::PropertyDescriptor& property)
    {
        if (property.type == Reflection::PropertyType::AssetRef) {
            LoadDecal();
        }
    }

    bool DecalComponent::RequiresComponent(const IComponent& other) const
    {
        return &other == static_cast<const IComponent*>(transform_);
    }

    std::optional<DecalDraw> DecalComponent::BuildDraw() const
    {
        if (!transform_ || !look_) {
            return std::nullopt;
        }
        DecalDraw draw;
        draw.world = transform_->Get().GetWorldMatrix();
        draw.size = size_;
        draw.look = look_.get();
        draw.color = { color_.x, color_.y, color_.z };
        draw.opacity = opacity_ * color_.w;
        draw.cell = cell_;
        draw.visibleDistance = visibleDistance_;
        draw.order = order_;
        draw.sequence = sequence_;
        return draw;
    }

    void DecalComponent::SetDecal(const std::string& path)
    {
        decal_.SetPath(path);
        LoadDecal();
    }

    void DecalComponent::SetSize(const Vector3& size)
    {
        size_ = { (std::max)(size.x, 0.0f), (std::max)(size.y, 0.0f), (std::max)(size.z, 0.0f) };
    }

    void DecalComponent::LoadDecal()
    {
        look_ = DecalLibrary::GetInstance().Get(decal_.GetPath());
    }
}
