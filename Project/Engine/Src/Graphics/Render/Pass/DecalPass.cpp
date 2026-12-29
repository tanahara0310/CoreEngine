#include "pch.h"
#include "DecalPass.h"

#include "Camera/View/ViewInfo.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Decal/DecalCVars.h"
#include "Graphics/Decal/DecalComponent.h"
#include "Graphics/Decal/DecalLibrary.h"
#include "Graphics/Decal/Decals.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Render/GBuffer/GBufferManager.h"
#include "Graphics/Render/GBuffer/GBufferMaterialTargets.h"
#include "Scene/SceneManager.h"

#include <optional>

namespace CoreEngine
{
    void DecalPass::DeclareResources(RenderGraphBuilder& builder, const RenderContext& context)
    {
        hasVisible_ = false;
        if (!DecalCVars::Enabled.Get() || !context.dxCommon || !context.decalRenderer || !context.gBufferManager || !context.sceneDepth
            || !context.frameViews) {
            return;
        }
        const std::optional<DecalDraw> preview = context.decalRenderer->TakePreview();
        if (DecalComponent::GetActive().empty() && !Decals::HasAny() && !preview) {
            return;
        }
        const ViewInfo& view = context.frameViews->Get(context.viewSettings.viewType);
        GameObjectManager* const objects =
            context.sceneManager ? context.sceneManager->GetCurrentGameObjectManager() : nullptr;
        if (!view.isValid || !objects) {
            return;
        }

#ifdef CORE_EDITOR
        DecalLibrary::GetInstance().CheckFileChanges();
#endif
        draws_.clear();
        for (const DecalComponent* const decal : DecalComponent::GetActive()) {
            const GameObject* const owner = decal->GetOwner();
            if (owner->GetObjectManager() != objects || owner->IsMarkedForDestroy()) {
                continue;
            }
            if (const std::optional<DecalDraw> draw = decal->BuildDraw()) {
                draws_.push_back(*draw);
            }
        }
        Decals::AppendDraws(*objects, draws_);
        if (preview) {
            draws_.push_back(*preview);
        }
        hasVisible_ = context.decalRenderer->Select(
            view, static_cast<uint32_t>(context.dxCommon->GetClientHeight()), draws_);
        if (!hasVisible_) {
            return;
        }

        GBufferMaterialTargets::Declare(builder);
    }

    void DecalPass::Execute(const RenderContext& context)
    {
        if (!hasVisible_) {
            return;
        }
        context.decalRenderer->Render(context.cmdList, context.frameViews->Get(context.viewSettings.viewType),
            GBufferMaterialTargets::Build(*context.gBufferManager, *context.sceneDepth));
    }
}
