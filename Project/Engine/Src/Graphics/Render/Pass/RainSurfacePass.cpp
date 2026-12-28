#include "pch.h"
#include "RainSurfacePass.h"

#include "Camera/View/ViewInfo.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/Rain/RainSystem.h"
#include "Graphics/Render/GBuffer/GBufferMaterialTargets.h"
#include "Graphics/Render/RenderingTechnique/Lighting/DeferredLightingTechnique.h"

namespace CoreEngine
{
    void RainSurfacePass::DeclareResources(RenderGraphBuilder& builder, const RenderContext& context)
    {
        hasWetSurface_ = context.rainSystem && context.rainSystem->HasWetSurface() && context.gBufferManager
            && context.sceneDepth && context.frameViews && context.frameViews->Get(context.viewSettings.viewType).isValid;
        if (hasWetSurface_) {
            GBufferMaterialTargets::Declare(builder);
        }
    }

    void RainSurfacePass::Execute(const RenderContext& context)
    {
        if (!hasWetSurface_) {
            return;
        }
        const DeferredLightingTechnique::WetSurfaceBinding shore =
            DeferredLightingTechnique::ResolveWetSurface(context.waterSurfaceState, context.waterShoreMeshDisplacement);
        RainSurfaceInput input;
        input.targets = GBufferMaterialTargets::Build(*context.gBufferManager, *context.sceneDepth);
        input.water = context.waterSurfaceState;
        input.shoreWetness = context.dxCommon->GetUploadRing().AllocateConstants(shore.constants);
        input.swashWetness = shore.swashWetness;
        input.map = &context.rainSystem->GetMap();
        context.rainSystem->GetSurfaceRenderer().Render(context.cmdList,
            context.frameViews->Get(context.viewSettings.viewType), context.rainSystem->GetState(), input);
    }
}
