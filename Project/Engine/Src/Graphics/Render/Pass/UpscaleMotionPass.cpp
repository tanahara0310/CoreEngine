#include "pch.h"
#include "UpscaleMotionPass.h"

#include "Camera/View/ViewInfo.h"
#include "Graphics/PostEffect/Effect/PostEffectManager.h"
#include "Graphics/PostEffect/Effect/PostEffectNames.h"
#include "Graphics/PostEffect/Effect/ToneMapping/ToneMapping.h"
#include "Graphics/Render/Pass/UpscalePass.h"
#include "Graphics/Render/RenderGraph.h"
#include "Graphics/Render/RenderTarget/OffscreenRenderTarget.h"
#include "Graphics/Render/RenderTarget/RenderTargetManager.h"
#include "Graphics/Render/RenderTarget/RenderTargetNames.h"
#include "Graphics/Upscaling/Upscaler.h"
#include "Scene/SceneManager.h"

#include <cmath>

namespace CoreEngine
{
    bool UpscaleMotionPass::IsActive(const RenderContext& context)
    {
        return Upscaler::NeedsMotion() && UpscalePass::IsActive(context);
    }

    void UpscaleMotionPass::DeclareResources(RenderGraphBuilder& builder, const RenderContext& context)
    {
        if (!IsActive(context)) {
            return;
        }
        builder.Read(FrameBlackboard::SceneDepth,
            D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferMotionVector, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.Write(FrameBlackboard::UpscaleMotion, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }

    void UpscaleMotionPass::Execute(const RenderContext& context)
    {
        if (!IsActive(context) || !context.renderTargetManager || !context.frameBlackboard || !context.frameViews) {
            return;
        }
        const ViewInfo& view = context.frameViews->Get(context.viewSettings.viewType);
        auto* const output = dynamic_cast<OffscreenRenderTarget*>(
            context.renderTargetManager->GetRenderTarget(RenderTargetNames::UpscaleMotion));
        Upscaler::MotionInput input;
        if (!view.isValid || !output
            || !context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::SceneDepth, input.depth)
            || !context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::GBufferMotionVector, input.motionVector)) {
            return;
        }
        input.view = &view;
        input.scene = context.sceneManager ? context.sceneManager->GetCurrentGameObjectManager() : nullptr;
        input.frameNumber = context.frameNumber;
        if (context.postEffectManager) {
            if (const auto* toneMapping =
                    context.postEffectManager->GetEffect<ToneMapping>(PostEffectNames::ToneMapping)) {
                input.exposureScale = std::exp2(toneMapping->GetFrameExposureEV());
            }
        }
        input.output = output->GetUAVHandle();
        input.width = static_cast<uint32_t>(output->GetWidth());
        input.height = static_cast<uint32_t>(output->GetHeight());
        context.upscaler->WriteMotion(context.cmdList, input);
    }
}
