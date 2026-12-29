#include "pch.h"
#include "UpscalePass.h"

#include "Graphics/Render/RenderGraph.h"
#include "Graphics/Render/RenderTarget/OffscreenRenderTarget.h"
#include "Graphics/Render/RenderTarget/RenderTargetManager.h"
#include "Graphics/Render/RenderTarget/RenderTargetNames.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Upscaling/Upscaler.h"

namespace CoreEngine
{
    bool UpscalePass::IsActive(const RenderContext& context)
    {
        if (context.viewSettings.viewType != RenderViewType::GameView || !context.dxCommon
            || !context.upscaler || !context.upscaler->IsInitialized()) {
            return false;
        }
        return context.dxCommon->GetRenderWidth() != context.dxCommon->GetClientWidth()
            || context.dxCommon->GetRenderHeight() != context.dxCommon->GetClientHeight();
    }

    void UpscalePass::DeclareResources(RenderGraphBuilder& builder, const RenderContext& context)
    {
        if (!IsActive(context)) {
            return;
        }
        builder.Read(inputResourceName_, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.Write(FrameBlackboard::UpscaleOutput, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }

    void UpscalePass::Execute(const RenderContext& context)
    {
        if (!IsActive(context) || !context.renderTargetManager || !context.frameBlackboard) {
            return;
        }
        auto* const output = dynamic_cast<OffscreenRenderTarget*>(
            context.renderTargetManager->GetRenderTarget(RenderTargetNames::UpscaleOutput));
        Upscaler::Input input;
        if (!output || !context.frameBlackboard->TryGetSrvHandle(inputResourceName_, input.color)) {
            return;
        }
        input.output = output->GetUAVHandle();
        input.outputWidth = static_cast<uint32_t>(output->GetWidth());
        input.outputHeight = static_cast<uint32_t>(output->GetHeight());
        context.upscaler->Execute(context.cmdList, input);
    }
}
