#include "pch.h"
#include "LightGridPass.h"

#include "Camera/View/ViewInfo.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/RHI/GraphicsCore.h"

namespace CoreEngine
{
    void LightGridPass::Execute(const RenderContext& context)
    {
        if (!context.lightManager || !context.dxCommon || !context.frameViews) {
            return;
        }
        context.lightManager->PrepareView(context.cmdList, context.frameViews->Get(context.viewSettings.viewType),
            static_cast<uint32_t>(context.dxCommon->GetRenderWidth()),
            static_cast<uint32_t>(context.dxCommon->GetRenderHeight()));
    }
}
