#include "pch.h"
#include "ClothComponent.h"

#include "EngineSystem/EngineSystem.h"
#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/Component/Render/MeshRendererComponent.h"
#include "GameObject/Component/Transform/TransformComponent.h"
#include "GameObject/GameObject.h"
#include "Graphics/Cloth/ClothCVars.h"
#include "Graphics/Material/MaterialInstance.h"
#include "Graphics/Model/Model.h"
#include "Graphics/Model/ModelResource.h"
#include "Graphics/Render/RenderDomainContext.h"
#include "Scene/Feature/PhysicsFeature.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/Logger/Logger.h"

#include <algorithm>
#include <cmath>
#include <utility>

REFLECT_REGISTER(CoreEngine::ClothComponent)
COMPONENT_REGISTER(CoreEngine::ClothComponent)

namespace CoreEngine
{
    namespace
    {
        /// 拡大率がこの割合より変わったら、布のデータを作り直す
        constexpr float kScaleTolerance = 0.001f;
        /// 布にできる拡大率の下限
        constexpr float kMinScale = 1.0e-4f;

        uint64_t NextClothId()
        {
            static uint64_t next = 0;
            return ++next;
        }

        /// @brief ワールド行列の軸ごとの拡大率（裏返しなら X を負にする）
        Vector3 ExtractScale(const Matrix4x4& world)
        {
            const Vector3 x = world.GetAxisX();
            const Vector3 y = world.GetAxisY();
            const Vector3 z = world.GetAxisZ();
            const float mirror = (Dot(Cross(x, y), z) < 0.0f) ? -1.0f : 1.0f;
            return { Length(x) * mirror, Length(y), Length(z) };
        }

        bool IsSameScale(const Vector3& a, const Vector3& b)
        {
            const auto same = [](float l, float r) { return std::abs(l - r) <= kScaleTolerance * std::abs(r); };
            return same(a.x, b.x) && same(a.y, b.y) && same(a.z, b.z);
        }
    }

    void ClothComponent::Awake()
    {
        clothId_ = NextClothId();
        if (GameObject* const owner = GetOwner()) {
            meshRenderer_ = owner->GetOrAddComponent<MeshRendererComponent>();
        }
    }

    void ClothComponent::OnEnable()
    {
        ++activeCount_;
        pendingSeconds_ = 0.0f;
    }

    void ClothComponent::OnDisable()
    {
        --activeCount_;
        StopDeforming();
        if (Model* const model = meshRenderer_ ? meshRenderer_->GetModel() : nullptr) {
            for (size_t i = 0; i < model->GetMaterialCount(); ++i) {
                model->GetMaterial(i)->SetForcedTwoSided(false);
            }
        }
    }

    bool ClothComponent::RequiresComponent(const IComponent& other) const
    {
        return &other == static_cast<const IComponent*>(meshRenderer_);
    }

    void ClothComponent::LateUpdate()
    {
        pendingSeconds_ += Time::DeltaTime();

        Model* const model = FindClothModel();
        if (!ClothCVars::Enabled.Get() || !model || !UpdateMesh(*model)) {
            StopDeforming();
            return;
        }

        EngineSystem* const engine = GetOwner()->GetEngineSystem();
        RenderDomainContext* const domain = engine ? engine->GetRenderDomainContext() : nullptr;
        if (!domain || !domain->EnsureClothInitialized()) {
            return;
        }
        model->EnableExternalDeformation();
        UpdateBounds();
    }

    Model* ClothComponent::FindClothModel() const
    {
        Model* const model = meshRenderer_ ? meshRenderer_->GetModel() : nullptr;
        return (model && model->GetModelResource() && !model->HasSkinCluster()) ? model : nullptr;
    }

    bool ClothComponent::UpdateMesh(const Model& model)
    {
        const ModelResource* const source = model.GetModelResource();
        const TransformComponent* const transform = meshRenderer_->GetTransformComponent();
        if (!transform) {
            return false;
        }
        const Vector3 scale = ExtractScale(transform->Get().GetWorldMatrix());
        if (meshSource_ == source && meshPinMode_ == pinMode_ && IsSameScale(scale, meshScale_)) {
            return mesh_ != nullptr;
        }
        if ((std::min)({ std::abs(scale.x), scale.y, scale.z }) < kMinScale) {
            return false;
        }

        meshSource_ = source;
        meshPinMode_ = pinMode_;
        meshScale_ = scale;
        mesh_ = ClothMesh::Build(source->GetModelData(), scale, pinMode_);

        const char* const name = GetOwner()->GetName().c_str();
        if (!mesh_) {
            Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System,
                "布: \"{}\" のモデルには三角形が無いので、布にできません", name);
        } else if (mesh_->pinnedCount == 0 && pinMode_ != ClothPinMode::None) {
            Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System,
                "布: \"{}\" には固定する頂点が無いので、落ち続けます（固定する所: {}）", name,
                kPinModeNames[static_cast<int>(pinMode_)]);
        }
        return mesh_ != nullptr;
    }

    void ClothComponent::UpdateBounds()
    {
        // 固定した所につながらない粒子はどこまでも動くので、いつも描く
        if (mesh_->freeCount > 0) {
            meshRenderer_->SetLocalBounds(BoundingBox());
            return;
        }
        const float reach = mesh_->reach * (1.05f + settings_.stretchiness);
        meshRenderer_->SetLocalBounds(mesh_->pinnedBounds.Expanded(
            Vector3{ reach / std::abs(meshScale_.x), reach / meshScale_.y, reach / meshScale_.z }));
    }

    void ClothComponent::StopDeforming()
    {
        if (!meshRenderer_) {
            return;
        }
        if (Model* const model = meshRenderer_->GetModel()) {
            model->DisableExternalDeformation();
        }
        meshRenderer_->ResetLocalBounds();
    }

    void ClothComponent::ApplyTwoSided()
    {
        Model* const model = FindClothModel();
        if (!model) {
            if (!warnedUnusable_ && meshRenderer_ && meshRenderer_->GetModel()) {
                warnedUnusable_ = true;
                Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System,
                    "布: \"{}\" は骨で動くモデルなので、布にできません", GetOwner()->GetName());
            }
            return;
        }
        for (size_t i = 0; i < model->GetMaterialCount(); ++i) {
            model->GetMaterial(i)->SetForcedTwoSided(true);
        }
    }

    float ClothComponent::TakePendingSeconds()
    {
        return std::exchange(pendingSeconds_, 0.0f);
    }

    std::optional<ClothFrameInput> ClothComponent::BuildFrameInput() const
    {
        Model* const model = FindClothModel();
        const TransformComponent* const transform = meshRenderer_ ? meshRenderer_->GetTransformComponent() : nullptr;
        if (!mesh_ || !model || !transform || !model->HasDeformedVertices()
            || model->GetModelResource() != meshSource_) {
            return std::nullopt;
        }

        ClothFrameInput input;
        input.id = clothId_;
        input.mesh = mesh_;
        input.settings = settings_;
        input.gravity = PhysicsFeature::GetGravity();
        input.world = transform->Get().GetWorldMatrix();
        input.owner = GetOwner();
        input.layer = layer_;
        input.output = model->EnableExternalDeformation();
        input.sourceVertices = model->GetModelResource()->GetVertexBuffer()->GetGPUVirtualAddress();
        return input;
    }

    std::string ClothComponent::GetLayerName() const
    {
        return ToString(layer_);
    }

    void ClothComponent::SetLayerName(const std::string& name)
    {
        TryParseCollisionLayer(name, layer_);
    }

    std::vector<std::string> ClothComponent::ListLayerNames(const void*)
    {
        return CollisionLayers::Names();
    }

    ClothSimulation* ClothComponent::FindSimulation() const
    {
        const GameObject* const owner = GetOwner();
        EngineSystem* const engine = owner ? owner->GetEngineSystem() : nullptr;
        RenderDomainContext* const domain = engine ? engine->GetRenderDomainContext() : nullptr;
        return domain ? domain->GetClothSimulation() : nullptr;
    }

    const ClothMeasurement* ClothComponent::RequestMeasurement() const
    {
        ClothSimulation* const simulation = FindSimulation();
        if (!simulation) {
            return nullptr;
        }
        simulation->RequestMeasurement();
        return simulation->FindMeasurement(clothId_);
    }

    int ClothComponent::GetParticleCount() const
    {
        return mesh_ ? static_cast<int>(mesh_->particles.size()) : 0;
    }

    float ClothComponent::GetAverageStretch() const
    {
        const ClothMeasurement* const measurement = RequestMeasurement();
        return measurement ? measurement->averageStretch * 100.0f : 0.0f;
    }

    float ClothComponent::GetMaxStretch() const
    {
        const ClothMeasurement* const measurement = RequestMeasurement();
        return measurement ? measurement->maxStretch * 100.0f : 0.0f;
    }
}
