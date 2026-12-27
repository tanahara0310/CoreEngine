#include "pch.h"
#include "ClothPreviewFeature.h"

#ifdef CORE_EDITOR

#include "GameObject/GameObjectManager.h"
#include "Graphics/Cloth/ClothComponent.h"

namespace CoreEngine
{
    void ClothPreviewFeature::Update(SceneContext& ctx, SceneUpdatePhase phase)
    {
        if (phase != SceneUpdatePhase::PostObjectUpdate || ClothComponent::GetActiveCount() == 0) {
            return;
        }
        ctx.gameObjectManager->ForEachComponent<ClothComponent>([](ClothComponent& cloth) { cloth.AdvancePreview(); });
    }
}

#endif
