#include "pch.h"
#include "RainDropPass.h"

#include "Camera/View/ViewInfo.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Rain/RainSystem.h"
#include "Graphics/Render/RenderingTechnique/Lighting/DeferredLightingTechnique.h"

namespace CoreEngine
{
    void RainDropPass::DeclareResources(RenderGraphBuilder& builder, const RenderContext& context)
    {
        isRaining_ = context.rainSystem && context.rainSystem->IsRaining() && context.frameViews
            && context.frameViews->Get(context.viewSettings.viewType).isValid;
        if (isRaining_) {
            ForwardQueuePassBase::DeclareResources(builder, context);
        }
    }

    void RainDropPass::Execute(const RenderContext& context)
    {
        if (isRaining_) {
            ForwardQueuePassBase::Execute(context);
        }
    }

    void RainDropPass::DrawQueue(const RenderContext& context)
    {
        const DeferredLightingTechnique::SkyAmbientBinding sky =
            DeferredLightingTechnique::ResolveSkyAmbient(context.atmosphereManager);
        RainDropInput input;
        input.map = &context.rainSystem->GetMap();
        input.water = context.waterSurfaceState;
        input.lights = context.lightManager;
        input.skyIrradianceSH = sky.irradianceSH;
        input.skyLightScale = sky.params.enabled != 0 ? sky.params.scale : 0.0f;
        input.viewHeight = static_cast<uint32_t>(context.dxCommon->GetClientHeight());
        context.rainSystem->GetDropRenderer().Render(context.cmdList,
            context.frameViews->Get(context.viewSettings.viewType), context.rainSystem->GetState(), input);
    }
}
