#include "pch.h"
#include "DDGIPass.h"
#include "Camera/View/ViewInfo.h"

#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RayTracing/Denoise/RTDenoiser.h"
#include "Graphics/RayTracing/Effect/RTEffectRegistry.h"
#include "Graphics/RayTracing/Effect/RTEffectSet.h"
#include "Graphics/RayTracing/GI/RTDynamicDiffuseGI.h"
#include "Graphics/RayTracing/RTHitShading.h"
#include "Graphics/RayTracing/RTScene.h"
#include "Graphics/Render/FrameBlackboard.h"
#include "Graphics/Render/RenderGraph.h"
#include "Scene/SceneManager.h"

namespace CoreEngine
{
    RT_EFFECT_REGISTER(RTDynamicDiffuseGI,
        .id = "DDGI",
        .group = nullptr,
        .passes = {
            RTEffectPassDesc::Of<DDGIUpdatePass>(RenderPassPhase::PreLighting, 10),
            RTEffectPassDesc::Of<DDGIScreenPass>(RenderPassPhase::PreLighting, 11),
        })

    void DDGIUpdatePass::DeclareResources(
        [[maybe_unused]] RenderGraphBuilder& builder, [[maybe_unused]] const RenderContext& context)
    {
        // 点の画像は効果が自分で持ち、状態も自分で移す
    }

    void DDGIUpdatePass::Execute(const RenderContext& context)
    {
        if (!context.cmdList || !context.dxCommon || !RTDynamicDiffuseGI::IsEnabledByCVar()) {
            return;
        }
        RTDynamicDiffuseGI* gi = FindRTEffect<RTDynamicDiffuseGI>(context);
        if (!gi || !gi->IsInitialized()) {
            return;
        }
        const ViewInfo* view = context.frameViews ? &context.frameViews->Get(context.viewSettings.viewType) : nullptr;
        const Vector3* viewPosition = (view && view->isValid) ? &view->position : nullptr;
        const uint64_t sceneLoadCount = context.sceneManager ? context.sceneManager->GetSceneLoadCount() : 0;
        gi->Update(context.cmdList, context.frameNumber, viewPosition, sceneLoadCount, BuildRTHitShadingInput(context),
            context.gpuProfiler);
    }

    void DDGIScreenPass::DeclareResources(RenderGraphBuilder& builder, [[maybe_unused]] const RenderContext& context)
    {
        if (!RTDynamicDiffuseGI::IsEnabledByCVar()) {
            return;
        }
        builder.Read(FrameBlackboard::SceneDepth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferNormalRoughness, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        // 出力は書き終えたらピクセルシェーダの読み取りの状態へ移る
        builder.Write(FrameBlackboard::DDGIScreen, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

    void DDGIScreenPass::Execute(const RenderContext& context)
    {
        if (!context.cmdList || !context.dxCommon || !context.frameViews || !RTDynamicDiffuseGI::IsEnabledByCVar()) {
            return;
        }
        RTDynamicDiffuseGI* gi = FindRTEffect<RTDynamicDiffuseGI>(context);
        const ViewInfo& view = context.frameViews->Get(context.viewSettings.viewType);
        RTDenoiseGuides guides;
        if (!gi || !view.isValid || !BuildRTDenoiseGuides(context, guides)) {
            return;
        }
        const bool written = gi->SampleScreen(context.cmdList, context.frameNumber,
            guides.sceneDepthSRV, guides.normalRoughnessSRV, view.invViewProjection, view.position,
            static_cast<uint32_t>(context.dxCommon->GetClientWidth()),
            static_cast<uint32_t>(context.dxCommon->GetClientHeight()),
            context.rtScene ? context.rtScene->GetHitTableIndices() : RTHitTableIndices{});
        // 書いたフレームだけ載せる（載っていなければ遅延ライティングは空の光で照らす）
        if (written && context.frameBlackboard) {
            context.frameBlackboard->SetResource(FrameBlackboard::DDGIScreen, gi->GetScreenSRV(), &gi->GetScreen());
        }
    }
}
