#include "pch.h"
#include "ClothSheetComponent.h"

#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/Component/Render/MeshRendererComponent.h"
#include "GameObject/GameObject.h"
#include "Graphics/Cloth/ClothSheetMeshGenerator.h"
#include "Graphics/Model/Model.h"

#include <memory>

REFLECT_REGISTER(CoreEngine::ClothSheetComponent)
COMPONENT_REGISTER(CoreEngine::ClothSheetComponent)

namespace CoreEngine
{
    void ClothSheetComponent::Awake()
    {
        if (GameObject* const owner = GetOwner()) {
            meshRenderer_ = owner->GetOrAddComponent<MeshRendererComponent>();
        }
        RebuildMesh();
    }

    void ClothSheetComponent::OnPropertyChanged(const Reflection::PropertyDescriptor& property)
    {
        (void)property;
        RebuildMesh();
    }

    bool ClothSheetComponent::RequiresComponent(const IComponent& other) const
    {
        return &other == static_cast<const IComponent*>(meshRenderer_);
    }

    void ClothSheetComponent::RebuildMesh()
    {
        if (!meshRenderer_) {
            return;
        }
        json materials = json::object();
        const bool hadModel = meshRenderer_->GetModel() != nullptr;
        if (hadModel) {
            meshRenderer_->SaveMaterialsToJson(materials);
        }
        meshRenderer_->SetPrimitive(std::make_unique<ClothSheetMeshGenerator>(width_, height_, spacing_));
        meshRenderer_->ReloadFromSpec();
        if (hadModel) {
            meshRenderer_->LoadMaterialsFromJson(materials);
        }
    }
}
