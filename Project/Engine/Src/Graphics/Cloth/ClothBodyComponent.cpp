#include "pch.h"
#include "ClothBodyComponent.h"

#include "GameObject/Component/Animation/AnimatorComponent.h"
#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/Component/Render/MeshRendererComponent.h"
#include "GameObject/Component/Transform/TransformComponent.h"
#include "GameObject/GameObject.h"
#include "Graphics/Cloth/ClothComponent.h"
#include "Graphics/Model/Model.h"
#include "Graphics/Model/ModelResource.h"
#include "Math/MathCore.h"
#include "Utility/Logger/Logger.h"

#include <algorithm>

REFLECT_REGISTER(CoreEngine::ClothBodyComponent)
COMPONENT_REGISTER(CoreEngine::ClothBodyComponent)

namespace CoreEngine
{
    namespace
    {
        constexpr const char* kCapsulesKey = "capsules";

        uint64_t NextBodyId()
        {
            static uint64_t next = 0;
            return ++next;
        }
    }

    void ClothBodyComponent::Awake()
    {
        bodyId_ = NextBodyId();
        if (GameObject* const owner = GetOwner()) {
            meshRenderer_ = owner->GetOrAddComponent<MeshRendererComponent>();
        }
    }

    bool ClothBodyComponent::RequiresComponent(const IComponent& other) const
    {
        return &other == static_cast<const IComponent*>(meshRenderer_);
    }

    const Model* ClothBodyComponent::FindModel() const
    {
        const Model* const model = meshRenderer_ ? meshRenderer_->GetModel() : nullptr;
        return (model && model->HasSkinCluster() && model->GetModelResource()
            && model->GetModelResource()->GetSkeleton()) ? model : nullptr;
    }

    const std::vector<ClothBodyCapsule>& ClothBodyComponent::GetFittedCapsules(const Model& model)
    {
        const ModelResource* const source = model.GetModelResource();
        const ClothComponent* const cloth = GetOwner()->GetComponent<ClothComponent>();
        const std::vector<std::string> clothMaterials = cloth ? cloth->GetShape().materials : std::vector<std::string>();
        if (source != fittedSource_ || clothMaterials != fittedClothMaterials_) {
            fittedSource_ = source;
            fittedClothMaterials_ = clothMaterials;
            fittedCapsules_ = FitClothBody(source->GetModelData(), *source->GetSkeleton(), cloth ? &cloth->GetShape() : nullptr);
            if (fittedCapsules_.size() > kMaxCapsules) {
                fittedCapsules_.resize(kMaxCapsules);
            }
        }
        return fittedCapsules_;
    }

    bool ClothBodyComponent::FitToModel()
    {
        const Model* const model = FindModel();
        if (!model) {
            return false;
        }
        capsules_ = GetFittedCapsules(*model);
        return true;
    }

    std::vector<std::string> ClothBodyComponent::ListJointNames() const
    {
        std::vector<std::string> names;
        if (const Model* const model = FindModel()) {
            for (const Joint& joint : model->GetModelResource()->GetSkeleton()->joints) {
                names.push_back(joint.name);
            }
        }
        return names;
    }

    ClothBodyInput ClothBodyComponent::BuildFrameInput()
    {
        ClothBodyInput input;
        input.id = bodyId_;
        input.layer = layer_;
        const Model* const model = FindModel();
        const TransformComponent* const transform = meshRenderer_ ? meshRenderer_->GetTransformComponent() : nullptr;
        if (!model || !transform) {
            if (!isModelChecked_ && meshRenderer_ && meshRenderer_->GetModel()) {
                isModelChecked_ = true;
                Logger::GetInstance().Warnf(LogCategory::System,
                    "布に当たる体: \"{}\" のモデルは骨で動かないので、カプセルを付けられません", GetOwner()->GetName());
            }
            return input;
        }
        const std::vector<ClothBodyCapsule>& capsules = capsules_.empty() ? GetFittedCapsules(*model) : capsules_;

        const Skeleton& skeleton = *model->GetModelResource()->GetSkeleton();
        const std::vector<Matrix4x4> joints = AnimatorComponent::CollectJointMatrices(*GetOwner(), skeleton);
        const Matrix4x4 world = transform->Get().GetWorldMatrix();
        const float scale =
            (std::max)({ Length(world.GetAxisX()), Length(world.GetAxisY()), Length(world.GetAxisZ()) });
        input.capsules.reserve(capsules.size());
        for (const ClothBodyCapsule& capsule : capsules) {
            const auto joint = skeleton.jointMap.find(capsule.joint);
            if (joint == skeleton.jointMap.end()) {
                continue;
            }
            const ClothBodyJointFrame frame(joints[static_cast<size_t>(joint->second)]);
            input.capsules.push_back({
                MathCore::CoordinateTransform::TransformCoord(frame.ToModel(capsule.start), world),
                MathCore::CoordinateTransform::TransformCoord(frame.ToModel(capsule.end), world),
                capsule.radius * scale });
        }
        return input;
    }

    void ClothBodyComponent::SaveCapsulesToJson(json& parameters) const
    {
        json capsules = json::array();
        for (const ClothBodyCapsule& capsule : capsules_) {
            capsules.push_back({
                { "joint", capsule.joint },
                { "start", JsonManager::Vector3ToJson(capsule.start) },
                { "end", JsonManager::Vector3ToJson(capsule.end) },
                { "radius", capsule.radius },
            });
        }
        parameters[kCapsulesKey] = std::move(capsules);
    }

    void ClothBodyComponent::LoadCapsulesFromJson(const json& parameters)
    {
        const auto it = parameters.find(kCapsulesKey);
        if (it == parameters.end() || !it->is_array()) {
            return;
        }
        capsules_.clear();
        for (const json& node : *it) {
            if (capsules_.size() >= kMaxCapsules) {
                break;
            }
            const ClothBodyCapsule defaults;
            capsules_.push_back({
                JsonManager::SafeGet(node, "joint", defaults.joint),
                JsonManager::SafeGetVector3(node, "start", defaults.start),
                JsonManager::SafeGetVector3(node, "end", defaults.end),
                (std::max)(JsonManager::SafeGet(node, "radius", defaults.radius), 0.0f),
            });
        }
    }

    std::string ClothBodyComponent::GetLayerName() const
    {
        return ToString(layer_);
    }

    void ClothBodyComponent::SetLayerName(const std::string& name)
    {
        TryParseCollisionLayer(name, layer_);
    }

    std::vector<std::string> ClothBodyComponent::ListLayerNames(const void*)
    {
        return CollisionLayers::Names();
    }
}
