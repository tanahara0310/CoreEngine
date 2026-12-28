#include "pch.h"
#include "ClothComponent.h"

#include "EngineSystem/EngineSystem.h"
#include "EngineSystem/PlaybackState.h"
#include "GameObject/Component/Animation/AnimatorComponent.h"
#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/Component/Render/MeshRendererComponent.h"
#include "GameObject/Component/Transform/TransformComponent.h"
#include "GameObject/GameObject.h"
#include "Graphics/Cloth/ClothCVars.h"
#include "Graphics/Cloth/ClothPaint.h"
#include "Graphics/Material/MaterialInstance.h"
#include "Graphics/Model/DeformedVertexBuffers.h"
#include "Graphics/Model/Model.h"
#include "Graphics/Model/ModelResource.h"
#include "Graphics/Model/Skeleton/BindPoseMesh.h"
#include "Graphics/Render/RenderDomainContext.h"
#include "Math/MathCore.h"
#include "Physics/CharacterControllerComponent.h"
#include "Scene/Feature/PhysicsFeature.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/Logger/Logger.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <variant>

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
        constexpr const char* kPaintKey = "paint";
        /// 粒子がこれより多ければ、粗い布で計算するように知らせる
        constexpr size_t kManyParticles = 4000;
        /// 布が 1 度に受け取れる、吹き飛ばす力の数
        constexpr size_t kMaxImpulses = 64;
        /// 吹き飛ばす力 1 つが足せる速さの上限 [m/s]
        constexpr float kMaxImpulseSpeed = 1000.0f;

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
        SetPreviewing(false);
        StopDeforming();
        needsReset_ = false;
        impulses_.clear();
        if (Model* const model = FindModel(); model && model == markedModel_) {
            for (const uint32_t index : markedMaterials_) {
                model->GetMaterial(index)->SetForcedTwoSided(false);
                model->GetMaterial(index)->SetForcedDecalRejection(false);
            }
        }
        markedModel_ = nullptr;
        markedMaterials_.clear();
    }

    bool ClothComponent::RequiresComponent(const IComponent& other) const
    {
        return &other == static_cast<const IComponent*>(meshRenderer_);
    }

    void ClothComponent::LateUpdate()
    {
        SetPreviewing(false);
        Advance(Time::DeltaTime());
    }

    void ClothComponent::SetPreviewing(bool isPreviewing)
    {
        if (isPreviewing == isPreviewing_) {
            return;
        }
        isPreviewing_ = isPreviewing;
        // 番号を変えて、最初の形から始めさせる
        clothId_ = NextClothId();
        pendingSeconds_ = 0.0f;
    }

    void ClothComponent::AdvancePreview()
    {
        if (!PlaybackStateManager::GetInstance().IsEditing()) {
            return;
        }
        if (isPreviewing_) {
            Advance(Time::UnscaledDeltaTime());
        } else {
            StopDeforming();
        }
    }

    void ClothComponent::Advance(float deltaSeconds)
    {
        pendingSeconds_ += deltaSeconds;

        Model* const model = FindModel();
        if (!ClothCVars::Enabled.Get() || !model || !UpdateMesh(*model)) {
            WarnAboutMesh();
            StopDeforming();
            return;
        }
        WarnAboutMesh();

        EngineSystem* const engine = GetOwner()->GetEngineSystem();
        RenderDomainContext* const domain = engine ? engine->GetRenderDomainContext() : nullptr;
        if (!domain || !domain->EnsureClothInitialized()) {
            return;
        }
        model->EnableExternalDeformation();
        isDeforming_ = true;
        UpdateBounds(*model);
    }

    Model* ClothComponent::FindModel() const
    {
        Model* const model = meshRenderer_ ? meshRenderer_->GetModel() : nullptr;
        return (model && model->GetModelResource()) ? model : nullptr;
    }

    const GameObject* ClothComponent::FindCharacter() const
    {
        const TransformComponent* transform = meshRenderer_ ? meshRenderer_->GetTransformComponent() : nullptr;
        for (; transform; transform = transform->GetParent()) {
            const GameObject* const object = transform->GetOwner();
            if (object && object->GetComponent<CharacterControllerComponent>()) {
                return object;
            }
        }
        return nullptr;
    }

    bool ClothComponent::UpdateMesh(const Model& model)
    {
        const ModelResource* const source = model.GetModelResource();
        const TransformComponent* const transform = meshRenderer_->GetTransformComponent();
        if (!transform) {
            return false;
        }
        const Vector3 scale = ExtractScale(transform->Get().GetWorldMatrix());
        if (meshSource_ == source && meshShape_ == shape_ && IsSameScale(scale, meshScale_)) {
            return mesh_ != nullptr;
        }
        if ((std::min)({ std::abs(scale.x), scale.y, scale.z }) < kMinScale) {
            return false;
        }

        const bool isSameSurface = mesh_ && meshSource_ == source && meshShape_.HasSameSurface(shape_)
            && IsSameScale(scale, meshScale_);
        std::shared_ptr<const ClothCoarseSurface> coarseSurface = isSameSurface ? mesh_->coarseSurface : nullptr;

        meshSource_ = source;
        meshShape_ = shape_;
        meshScale_ = scale;
        isMeshChecked_ = false;
        mesh_ = ClothMesh::Build(source->GetModelData(),
            model.HasSkinCluster() ? &*source->GetSkeleton() : nullptr, scale, shape_, std::move(coarseSurface));
        return mesh_ != nullptr;
    }

    std::shared_ptr<const ClothMesh> ClothComponent::FindMesh()
    {
        const Model* const model = FindModel();
        return (model && UpdateMesh(*model)) ? mesh_ : nullptr;
    }

    std::vector<Vector3> ClothComponent::MakePosedParticles()
    {
        const std::shared_ptr<const ClothMesh> mesh = FindMesh();
        const TransformComponent* const transform = meshRenderer_ ? meshRenderer_->GetTransformComponent() : nullptr;
        if (!mesh || !transform) {
            return {};
        }
        std::vector<Vector3> positions;
        positions.reserve(mesh->particles.size());
        if (mesh->isSkinned) {
            std::vector<uint32_t> vertices;
            vertices.reserve(mesh->particles.size());
            for (const ClothGpu::Particle& particle : mesh->particles) {
                vertices.push_back(particle.modelVertex);
            }
            const Skeleton& skeleton = *meshSource_->GetSkeleton();
            positions = MakePosedPositions(meshSource_->GetModelData(), skeleton,
                AnimatorComponent::CollectJointMatrices(*GetOwner(), skeleton), vertices);
        } else {
            for (const ClothGpu::Particle& particle : mesh->particles) {
                positions.push_back(particle.restPosition);
            }
        }
        const Matrix4x4 world = transform->Get().GetWorldMatrix();
        for (Vector3& position : positions) {
            position = MathCore::CoordinateTransform::TransformCoord(position, world);
        }
        return positions;
    }

    void ClothComponent::SetPaintedRatios(std::span<const float> ratios)
    {
        const std::shared_ptr<const ClothMesh> mesh = FindMesh();
        if (!mesh || ratios.size() != mesh->particles.size()) {
            return;
        }
        std::vector<Vector3> positions;
        positions.reserve(mesh->particles.size());
        for (const ClothGpu::Particle& particle : mesh->particles) {
            const auto& position = meshSource_->GetModelData().vertices[particle.modelVertex].position;
            positions.push_back({ position.x, position.y, position.z });
        }
        shape_.pinMode = ClothPinMode::Painted;
        shape_.paint = std::make_shared<const ClothPaint>(positions, ratios);
    }

    void ClothComponent::WarnAboutMesh()
    {
        if (isMeshChecked_ || !meshSource_) {
            return;
        }
        isMeshChecked_ = true;
        const char* const name = GetOwner()->GetName().c_str();
        if (!mesh_) {
            Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System,
                "布: \"{}\" には布にする三角形が無いので、布にできません", name);
        } else if (mesh_->pinnedCount == 0 && shape_.pinMode != ClothPinMode::None) {
            Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System,
                "布: \"{}\" には固定する頂点が無いので、落ち続けます（固定する所: {}）", name,
                kPinModeNames[static_cast<int>(shape_.pinMode)]);
        }
        if (mesh_ && mesh_->particles.size() > kManyParticles) {
            Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System,
                "布: \"{}\" は粒子が {} 個あり、計算が重くなります（「粗い布を自動で作る」で減らせます）", name,
                mesh_->particles.size());
        }
    }

    void ClothComponent::AddImpulse(const Vector3& center, float radius, float speed)
    {
        const bool isUsable = std::isfinite(center.x) && std::isfinite(center.y) && std::isfinite(center.z)
            && std::isfinite(radius) && radius > 0.0f && std::isfinite(speed);
        if (isUsable && impulses_.size() < kMaxImpulses) {
            impulses_.push_back({ center, radius, std::clamp(speed, -kMaxImpulseSpeed, kMaxImpulseSpeed) });
        }
    }

    void ClothComponent::SavePaintToJson(json& parameters) const
    {
        if (shape_.paint) {
            parameters[kPaintKey] = shape_.paint->ToJson();
        }
    }

    void ClothComponent::LoadPaintFromJson(const json& parameters)
    {
        const auto it = parameters.find(kPaintKey);
        shape_.paint = (it != parameters.end()) ? ClothPaint::FromJson(*it) : nullptr;
        if (it != parameters.end() && !shape_.paint) {
            Logger::GetInstance().Warnf(LogCategory::System, "布: \"{}\" の塗った値を読めません",
                GetOwner() ? GetOwner()->GetName() : std::string());
        }
    }

    void ClothComponent::UpdateBounds(const Model& model)
    {
        // 固定した所から布の長さまでと、付いていく先から動ける距離までの、小さい方まで届く
        constexpr float kUnlimited = (std::numeric_limits<float>::max)();
        const float tether = (mesh_->freeCount == 0) ? mesh_->reach * (1.05f + settings_.stretchiness) : kUnlimited;
        const float limit = (settings_.maxDistance > 0.0f) ? settings_.maxDistance : kUnlimited;
        const float distance = (std::min)(tether, limit);
        if (distance == kUnlimited) {
            // どこまでも動くので、いつも描く
            meshRenderer_->SetLocalBounds(BoundingBox());
            return;
        }
        const BoundingBox& start = mesh_->isSkinned ? model.GetModelResource()->GetLocalBoundingBox()
            : (tether <= limit) ? mesh_->pinnedBounds : mesh_->restBounds;
        meshRenderer_->SetLocalBounds(start.Expanded(
            Vector3{ distance / std::abs(meshScale_.x), distance / meshScale_.y, distance / meshScale_.z }));
    }

    void ClothComponent::StopDeforming()
    {
        if (!isDeforming_) {
            return;
        }
        isDeforming_ = false;
        if (Model* const model = FindModel()) {
            model->DisableExternalDeformation();
        }
        meshRenderer_->ResetLocalBounds();
    }

    void ClothComponent::MarkMaterials()
    {
        Model* const model = FindModel();
        if (!model) {
            return;
        }
        if (model != markedModel_) {
            markedModel_ = model;
            markedMaterials_.clear();
        }
        const ModelData& data = model->GetModelResource()->GetModelData();
        std::vector<uint32_t> materials;
        for (uint32_t i = 0; i < static_cast<uint32_t>(model->GetMaterialCount()); ++i) {
            const bool isCloth = shape_.IsClothMaterial(data, i);
            const bool wasCloth =
                std::find(markedMaterials_.begin(), markedMaterials_.end(), i) != markedMaterials_.end();
            if (isCloth || wasCloth) {
                model->GetMaterial(i)->SetForcedTwoSided(isCloth);
                model->GetMaterial(i)->SetForcedDecalRejection(isCloth);
            }
            if (isCloth) {
                materials.push_back(i);
            }
        }
        markedMaterials_ = std::move(materials);
    }

    float ClothComponent::TakePendingSeconds()
    {
        return std::exchange(pendingSeconds_, 0.0f);
    }

    std::optional<ClothFrameInput> ClothComponent::BuildFrameInput() const
    {
        Model* const model = FindModel();
        const TransformComponent* const transform = meshRenderer_ ? meshRenderer_->GetTransformComponent() : nullptr;
        if (!isDeforming_ || !mesh_ || !model || !transform || !model->HasDeformedVertices()
            || model->GetModelResource() != meshSource_ || model->HasSkinCluster() != mesh_->isSkinned) {
            return std::nullopt;
        }

        ClothFrameInput input;
        input.id = clothId_;
        input.mesh = mesh_;
        input.settings = settings_;
        input.gravity = PhysicsFeature::GetGravity();
        input.world = transform->Get().GetWorldMatrix();
        input.owner = GetOwner();
        input.character = FindCharacter();
        input.layer = layer_;
        input.output = model->EnableExternalDeformation();
        input.sourceVertices = model->GetModelResource()->GetVertexBuffer()->GetGPUVirtualAddress();
        return input;
    }

    void ClothComponent::TakeRequests(ClothFrameInput& input, bool isAdvancing)
    {
        input.resetShape = std::exchange(needsReset_, false);
        if (isAdvancing) {
            input.impulses = std::exchange(impulses_, {});
        }
    }

    void ClothComponent::PrepareSkinnedVertices(
        ID3D12GraphicsCommandList* cmdList, ClothFrameInput& input, bool wasResting) const
    {
        Model* const model = FindModel();
        if (!model || !input.mesh->isSkinned) {
            return;
        }
        if (input.rate != ClothRate::Rest) {
            model->RedoGPUSkinning(cmdList);
            input.skinnedVertices = input.output->GetVertexBufferView().BufferLocation;
        } else if (!wasResting) {
            model->DisableExternalDeformation();
        }
    }

    BoundingBox ClothComponent::GetWorldBounds() const
    {
        return meshRenderer_ ? meshRenderer_->GetWorldBoundingBox() : BoundingBox();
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

    Reflection::PropertyDescriptor ClothComponent::MakeMaterialsProperty()
    {
        using Reflection::ArrayValue;
        using Reflection::PropertyDescriptor;
        PropertyDescriptor p;
        p.name = "materials";
        p.displayName = "布にする材質";
        p.tooltip = "モデルのうち、この材質で描く部分だけを布にする。空なら全部を布にする";
        p.type = Reflection::PropertyType::Array;
        p.elementType = Reflection::PropertyType::String;
        p.stringChoices = &ListMaterialNames;
        p.get = [](const PropertyDescriptor&, const void* o, void* out) {
            ArrayValue& array = *static_cast<ArrayValue*>(out);
            array.elements.clear();
            for (const std::string& name : static_cast<const ClothComponent*>(o)->shape_.materials) {
                array.elements.emplace_back(std::in_place_type<std::string>, name);
            }
        };
        p.set = [](const PropertyDescriptor&, void* o, const void* in) {
            std::vector<std::string>& materials = static_cast<ClothComponent*>(o)->shape_.materials;
            materials.clear();
            for (const ArrayValue::Element& element : static_cast<const ArrayValue*>(in)->elements) {
                const std::string* const name = std::get_if<std::string>(&element);
                materials.push_back(name ? *name : std::string());
            }
        };
        return p;
    }

    std::vector<std::string> ClothComponent::ListMaterialNames(const void* instance)
    {
        std::vector<std::string> names;
        if (const Model* const model = static_cast<const ClothComponent*>(instance)->FindModel()) {
            for (const MaterialAsset& material : model->GetModelResource()->GetModelData().materials) {
                if (!material.name.empty() && std::find(names.begin(), names.end(), material.name) == names.end()) {
                    names.push_back(material.name);
                }
            }
        }
        return names;
    }

    std::vector<std::string> ClothComponent::ListJointNames(const void* instance)
    {
        std::vector<std::string> names;
        const Model* const model = static_cast<const ClothComponent*>(instance)->FindModel();
        if (model && model->GetModelResource()->GetSkeleton()) {
            for (const Joint& joint : model->GetModelResource()->GetSkeleton()->joints) {
                names.push_back(joint.name);
            }
        }
        return names;
    }

    bool ClothComponent::PinsByJoint(const void* instance)
    {
        return static_cast<const ClothComponent*>(instance)->shape_.pinMode == ClothPinMode::JointDistance;
    }

    bool ClothComponent::IsOnSkinnedModel(const void* instance)
    {
        const Model* const model = static_cast<const ClothComponent*>(instance)->FindModel();
        return model && model->HasSkinCluster();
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

    float ClothComponent::EstimateSpacing(uint32_t particleCount) const
    {
        const Model* const model = FindModel();
        const TransformComponent* const transform = meshRenderer_ ? meshRenderer_->GetTransformComponent() : nullptr;
        if (!model || !transform) {
            return 0.0f;
        }
        const ModelResource& source = *model->GetModelResource();
        return ClothMesh::EstimateSpacing(source.GetModelData(), model->HasSkinCluster() ? &*source.GetSkeleton() : nullptr,
            ExtractScale(transform->Get().GetWorldMatrix()), shape_, particleCount);
    }

    int ClothComponent::GetParticleCount() const
    {
        return mesh_ ? static_cast<int>(mesh_->particles.size()) : 0;
    }

    int ClothComponent::GetFollowerCount() const
    {
        return mesh_ ? static_cast<int>(mesh_->followers.size()) : 0;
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
