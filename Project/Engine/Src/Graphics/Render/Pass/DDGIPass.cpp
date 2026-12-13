#include "pch.h"
#include "DDGIPass.h"
#include "Camera/View/ViewInfo.h"

#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RayTracing/Debug/RTDebugCollect.h"
#include "Graphics/RayTracing/Debug/RTDebugRegistry.h"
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

    RT_DEBUG_EFFECT_REGISTER(kDDGIEffect,
        .id = "DDGI",
        .label = "動く光の照り返し（DDGI）",
        .cvarPrefix = "r.DDGI",
        .passNames = { "DDGIUpdate", "DDGIScreen" },
        .stageLabels = { "点を測って混ぜる", "画面の画素で読む" },
        .collect = CollectGameViewDispatch<RTDynamicDiffuseGI, RTDebugGameViewRow::OnlyDispatched>);

#ifdef CORE_EDITOR
    namespace
    {
        /// @brief 測ったことのある点の画像を引く
        bool ResolveProbeImage(const RenderContext& context, DDGIProbeImage image, RTDebugSource& out)
        {
            RTDynamicDiffuseGI* gi = FindRTEffect<RTDynamicDiffuseGI>(context);
            if (!gi || !gi->IsInitialized() || !gi->HasProbes()) {
                return false;
            }
            out.resource = &gi->GetProbeImage(image);
            out.srv = gi->GetProbeImageSRV(image);
            return out.resource->IsValid() && out.srv.ptr != 0;
        }
    }
#endif

    RT_DEBUG_CHANNEL_REGISTER(
        .effect = "動く光の照り返し（DDGI）",
        .stage = "点を測って混ぜる",
        .name = "点の照り返し",
        .description = "点ごとに八面体に畳んだ照り返し（8 × 8・縁を含む）。段を縦に並べる。"
            "値は 1/5 乗で持つので、画は本当の明るさより明るく出る（本当の値は 5 乗）。A は明るさの最近の平均",
        .components = { "R", "G", "B", "明るさの最近の平均" },
        .rangeMin = 0.0f,
        .rangeMax = 1.0f,
        .viewMode = RTDebugViewMode::Color,
        .screenSpace = false,
        .resolve = [](const RenderContext& context, uint32_t, RTDebugSource& out) {
            return ResolveProbeImage(context, DDGIProbeImage::Irradiance, out);
        })

    RT_DEBUG_CHANNEL_REGISTER(
        .effect = "動く光の照り返し（DDGI）",
        .stage = "点を測って混ぜる",
        .name = "点から見た距離",
        .description = "点ごとに八面体に畳んだ、その向きの面までの距離（16 × 16・縁を含む）。"
            "R は平均 [m]、G は二乗の平均。壁の向こうの点を数えない重みに使う",
        .components = { "距離の平均", "距離の二乗の平均" },
        .rangeMin = 0.0f,
        .rangeMax = 10.0f,
        .viewMode = RTDebugViewMode::FalseColor,
        .screenSpace = false,
        .resolve = [](const RenderContext& context, uint32_t, RTDebugSource& out) {
            return ResolveProbeImage(context, DDGIProbeImage::Distance, out);
        })

    RT_DEBUG_CHANNEL_REGISTER(
        .effect = "動く光の照り返し（DDGI）",
        .stage = "点を測って混ぜる",
        .name = "点の状態",
        .description = "点ごとに 1 画素。RGB は格子の位置からずらした量 [m]。"
            "A は混ぜた回数（大きく変わった点は小さく戻す。0 = まだ測っていない・負 = 使わない点。"
            "-1 = まわりに面が無い・-2 = 物に埋まっている）",
        .components = { "ずらした量 X", "ずらした量 Y", "ずらした量 Z", "混ぜた回数" },
        .rangeMin = 0.0f,
        .rangeMax = 8.0f,
        .viewMode = RTDebugViewMode::Signed,
        .component = 3,
        .screenSpace = false,
        .resolve = [](const RenderContext& context, uint32_t, RTDebugSource& out) {
            return ResolveProbeImage(context, DDGIProbeImage::ProbeData, out);
        })

    RT_DEBUG_CHANNEL_REGISTER(
        .effect = "動く光の照り返し（DDGI）",
        .stage = "画面の画素で読む",
        .name = "照り返し",
        .description = "画素が読んだ照り返し（強さを掛ける前。r.DDGI.HalfResolution のときは縦横半分）。"
            "A は使った割合（0 = 入れ物の外か背景）",
        .components = { "R", "G", "B", "使った割合" },
        .rangeMin = 0.0f,
        .rangeMax = 1.0f,
        .viewMode = RTDebugViewMode::Color,
        .resolve = [](const RenderContext& context, uint32_t, RTDebugSource& out) {
            return ResolveFrameBlackboardImage(context, FrameBlackboard::DDGIScreen, out);
        })

    void DDGIUpdatePass::DeclareResources(
        [[maybe_unused]] RenderGraphBuilder& builder, [[maybe_unused]] const RenderContext& context)
    {
        // 点の画像は効果が自分で持ち、状態も自分で移す
    }

    void DDGIUpdatePass::Execute(const RenderContext& context)
    {
        if (!context.cmdList || !context.dxCommon || !RTDynamicDiffuseGI::IsEnabledByCVar() || !kDDGIEffect.IsActive()) {
            return;
        }
        RTDynamicDiffuseGI* gi = FindRTEffect<RTDynamicDiffuseGI>(context);
        if (!gi || !gi->IsInitialized()) {
            return;
        }
        const ViewInfo* view = context.frameViews ? &context.frameViews->Get(context.viewSettings.viewType) : nullptr;
        const Vector3* viewPosition = (view && view->isValid) ? &view->position : nullptr;
        const uint64_t sceneLoadCount = context.sceneManager ? context.sceneManager->GetSceneLoadCount() : 0;
        gi->Update(context.cmdList, context.frameNumber, viewPosition, sceneLoadCount, context.lightManager,
            context.rtScene, BuildRTHitShadingInput(context), context.gpuProfiler);
    }

    void DDGIScreenPass::DeclareResources(RenderGraphBuilder& builder, [[maybe_unused]] const RenderContext& context)
    {
        if (!RTDynamicDiffuseGI::IsEnabledByCVar() || !kDDGIEffect.IsActive()) {
            return;
        }
        builder.Read(FrameBlackboard::SceneDepth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferNormalRoughness, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        // 出力は書き終えたらピクセルシェーダの読み取りの状態へ移る
        builder.Write(FrameBlackboard::DDGIScreen, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

    void DDGIScreenPass::Execute(const RenderContext& context)
    {
        if (!context.cmdList || !context.dxCommon || !context.frameViews || !RTDynamicDiffuseGI::IsEnabledByCVar()
            || !kDDGIEffect.IsActive()) {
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
