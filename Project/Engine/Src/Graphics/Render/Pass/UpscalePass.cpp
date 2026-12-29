#include "pch.h"
#include "UpscalePass.h"

#include "Camera/View/ViewInfo.h"
#include "Graphics/RayTracing/Effect/RTEffectSet.h"
#include "Graphics/RayTracing/Reflection/RTReflection.h"
#include "Graphics/Render/RenderGraph.h"
#include "Graphics/Render/RenderTarget/OffscreenRenderTarget.h"
#include "Graphics/Render/RenderTarget/RenderTargetManager.h"
#include "Graphics/Render/RenderTarget/RenderTargetNames.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Upscaling/Upscaler.h"
#include "Graphics/Upscaling/Upscaling.h"

namespace CoreEngine
{
    bool UpscalePass::IsActive(const RenderContext& context)
    {
        if (context.viewSettings.viewType != RenderViewType::GameView || !context.dxCommon
            || !context.upscaler || !context.upscaler->IsInitialized()) {
            return false;
        }
        return (Upscaler::NeedsMotion() && Upscaling::GetActiveMethod() != UpscaleMethod::Off)
            || context.dxCommon->GetRenderWidth() != context.dxCommon->GetClientWidth()
            || context.dxCommon->GetRenderHeight() != context.dxCommon->GetClientHeight();
    }

    void UpscalePass::KeepColorForNextFrame(const RenderContext& context) const
    {
        RenderTarget* const source =
            context.renderTargetManager->GetRenderTarget(context.viewSettings.sceneColorTargetName);
        RenderTarget* const destination =
            context.renderTargetManager->GetRenderTarget(RenderTargetNames::UpscalePreviousColor);
        if (!source || !destination || !WantsPreviousColor()) {
            return;
        }
        {
            BarrierBatch batch(context.cmdList);
            batch.Transition(source->Resource(), D3D12_RESOURCE_STATE_COPY_SOURCE);
            batch.Transition(destination->Resource(), D3D12_RESOURCE_STATE_COPY_DEST);
        }
        context.cmdList->CopyResource(destination->GetResource(), source->GetResource());
        BarrierBatch batch(context.cmdList);
        batch.Transition(source->Resource(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        batch.Transition(destination->Resource(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }

    void UpscalePass::SetGuideInput(const RenderContext& context, RayReconstructionGuides::Input& guides)
    {
        const FrameBlackboard& blackboard = *context.frameBlackboard;
        const bool hasGBuffer = context.frameViews
            && blackboard.TryGetSrvHandle(FrameBlackboard::SceneDepth, guides.depth)
            && blackboard.TryGetSrvHandle(FrameBlackboard::GBufferAlbedoAO, guides.albedo)
            && blackboard.TryGetSrvHandle(FrameBlackboard::GBufferNormalRoughness, guides.normalRoughness)
            && blackboard.TryGetSrvHandle(FrameBlackboard::GBufferEmissiveMetallic, guides.emissiveMetallic);
        guides.view = hasGBuffer ? &context.frameViews->Get(context.viewSettings.viewType) : nullptr;

        RTReflection* const reflection = FindRTEffect<RTReflection>(context);
        if (!reflection || !reflection->IsDispatchedThisFrame()) {
            return;
        }
        {
            BarrierBatch batch(context.cmdList);
            batch.Transition(reflection->GetTrace(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        guides.reflectionTrace = reflection->GetTraceSRV();
        guides.normalRoughness = reflection->GetSurfaceSRV();
    }

    bool UpscalePass::WantsPreviousColor()
    {
        return static_cast<UpscaleDebugView>(UpscaleCVars::DebugView.Get()) == UpscaleDebugView::Reprojection;
    }

    void UpscalePass::DeclareResources(RenderGraphBuilder& builder, const RenderContext& context)
    {
        if (!IsActive(context)) {
            return;
        }
        builder.Read(inputResourceName_, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        if (Upscaler::NeedsMotion()) {
            builder.Read(FrameBlackboard::UpscaleMotion, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            builder.Read(FrameBlackboard::SceneDepth,
                D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        if (Upscaling::IsRayReconstructionActive()) {
            builder.Read(FrameBlackboard::GBufferAlbedoAO, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            builder.Read(FrameBlackboard::GBufferNormalRoughness, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            builder.Read(FrameBlackboard::GBufferEmissiveMetallic, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        builder.Read(FrameBlackboard::UpscalePreviousColor, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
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
        const auto resourceOf = [&context](const std::string& name) -> ID3D12Resource* {
            GpuResource* resource = nullptr;
            return context.frameBlackboard->TryResolveResource(name, resource) ? resource->Get() : nullptr;
        };
        input.colorResource = resourceOf(inputResourceName_);
        input.depthResource = resourceOf(FrameBlackboard::SceneDepth);
        input.motionResource = resourceOf(FrameBlackboard::UpscaleMotion);
        input.outputResource = output->GetResource();
        input.output = output->GetUAVHandle();
        input.outputWidth = static_cast<uint32_t>(output->GetWidth());
        input.outputHeight = static_cast<uint32_t>(output->GetHeight());
        if (Upscaler::NeedsMotion()) {
            context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::UpscaleMotion, input.motion);
            context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::SceneDepth, input.depth);
        }
        context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::UpscalePreviousColor, input.previousColor);
        if (Upscaling::IsRayReconstructionActive()) {
            SetGuideInput(context, input.guides);
        }
        context.upscaler->Execute(context.cmdList, input);
        KeepColorForNextFrame(context);
    }
}
