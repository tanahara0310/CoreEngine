#include "pch.h"
#include "DDGIPass.h"
#include "Camera/View/ViewInfo.h"

#include "Graphics/RayTracing/Effect/RTEffectRegistry.h"
#include "Graphics/RayTracing/Effect/RTEffectSet.h"
#include "Graphics/RayTracing/GI/RTDynamicDiffuseGI.h"
#include "Graphics/RayTracing/RTHitShading.h"
#include "Scene/SceneManager.h"

namespace CoreEngine
{
    RT_EFFECT_REGISTER(RTDynamicDiffuseGI,
        .id = "DDGI",
        .group = nullptr,
        .passes = {
            RTEffectPassDesc::Of<DDGIUpdatePass>(RenderPassPhase::PreLighting, 10),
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
}
