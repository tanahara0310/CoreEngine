#include "pch.h"
#include "RTReflectionPass.h"

#include "Camera/View/ViewInfo.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RayTracing/Debug/RTDebugCollect.h"
#include "Graphics/RayTracing/Debug/RTDebugRegistry.h"
#include "Graphics/RayTracing/Denoise/RTDenoiser.h"
#include "Graphics/RayTracing/Effect/RTEffectRegistry.h"
#include "Graphics/RayTracing/Effect/RTEffectSet.h"
#include "Graphics/RayTracing/RTHitShading.h"
#include "Graphics/RayTracing/Reflection/RTReflection.h"
#include "Graphics/Render/FrameBlackboard.h"
#include "Graphics/Render/Pass/DeferredLightingPass.h"
#include "Graphics/Render/RenderGraph.h"
#include "Graphics/Water/WaterSurfaceData.h"
#include "Graphics/Render/RenderingTechnique/Lighting/DeferredLightingTechnique.h"
#include "Graphics/RHI/Resource/UploadRing.h"

namespace CoreEngine
{
    RT_EFFECT_REGISTER(RTReflection,
        .id = "RTReflection",
        .group = nullptr,
        .passes = {
            RTEffectPassDesc::Of<RTReflectionTracePass>(RenderPassPhase::PreLighting, 22),
            RTEffectPassDesc::Of<RTReflectionResolvePass>(RenderPassPhase::PreLighting, 23),
            RTEffectPassDesc::Of<RTReflectionTemporalPass>(RenderPassPhase::PreLighting, 24),
            RTEffectPassDesc::Of<RTReflectionBlurPass>(RenderPassPhase::PreLighting, 25),
        })

    RT_DEBUG_EFFECT_REGISTER(kRTReflectionEffect,
        .id = "RTReflection",
        .label = "物の映り込み",
        .cvarPrefix = "r.RTReflection",
        .passNames = { "RTReflectionTrace", "RTReflectionResolve", "RTReflectionTemporal", "RTReflectionBlur" },
        .stageLabels = { "トレース", "まわりから借りる", "前と重ねる", "仕上げ" },
        .collect = CollectGameViewDispatch<RTReflection, RTDebugGameViewRow::OnlyDispatched>);

#ifdef CORE_EDITOR
    namespace
    {
        /// @brief 物の映り込みの中間結果の種類
        enum class ReflectionDebugImage { Trace, Resolved, History };

        /// @brief 今フレームに書いた物の映り込みの中間結果を引く
        bool ResolveReflectionImage(const RenderContext& context, ReflectionDebugImage image, RTDebugSource& out)
        {
            RTReflection* reflection = FindRTEffect<RTReflection>(context);
            if (!reflection || !reflection->IsDispatchedThisFrame()
                || (image != ReflectionDebugImage::Trace && !reflection->GetSettings().denoise)) {
                return false;
            }
            switch (image) {
            case ReflectionDebugImage::Trace:
                out.resource = &reflection->GetTrace();
                out.srv = reflection->GetTraceSRV();
                break;
            case ReflectionDebugImage::Resolved:
                out.resource = &reflection->GetResolved();
                out.srv = reflection->GetResolvedSRV();
                break;
            default:
                out.resource = &reflection->GetHistory();
                out.srv = reflection->GetHistorySRV();
                break;
            }
            return out.resource->IsValid() && out.srv.ptr != 0;
        }
    }
#endif

    RT_DEBUG_CHANNEL_REGISTER(
        .effect = "物の映り込み",
        .stage = "トレース",
        .name = "撃ったまま",
        .description = "面の粗さに合わせて散らした向きへ撃ったレイの明るさ（面の色と反射の強さを掛ける前）。"
            "粗い面はざらつき、2x2 に 1 本だけ撃つので網目になるのが正しい。A は当たった距離 [m]（-1 = 撃っていない画素・-1.5 = 2x2 の代表のレイを使う画素・-2 以下 = 動く物に当たった）",
        .components = { "R", "G", "B", "当たった距離 [m]" },
        .rangeMin = 0.0f,
        .rangeMax = 1.0f,
        .viewMode = RTDebugViewMode::Color,
        .resolve = [](const RenderContext& context, uint32_t, RTDebugSource& out) {
            return ResolveReflectionImage(context, ReflectionDebugImage::Trace, out);
        })

    RT_DEBUG_CHANNEL_REGISTER(
        .effect = "物の映り込み",
        .stage = "まわりから借りる",
        .name = "借りて混ぜた後",
        .description = "まわりの画素が撃ったレイを借りて混ぜた明るさ。鏡と、物に接している所は撃ったままと同じになる。"
            "A は当たった距離（近い当たりを優先して平均）[m]（-1 = 撃っていない画素・-2 以下 = 動く物が映っている）",
        .components = { "R", "G", "B", "当たった距離 [m]" },
        .rangeMin = 0.0f,
        .rangeMax = 1.0f,
        .viewMode = RTDebugViewMode::Color,
        .resolve = [](const RenderContext& context, uint32_t, RTDebugSource& out) {
            return ResolveReflectionImage(context, ReflectionDebugImage::Resolved, out);
        })

    RT_DEBUG_CHANNEL_REGISTER(
        .effect = "物の映り込み",
        .stage = "前と重ねる",
        .name = "重ねた結果",
        .description = "前のフレームと重ねた明るさ。A は重ねた数（1 = 今のフレームだけ・0 = 撃っていない画素）。"
            "鏡と、物に接している所は重ねないので 1 のまま。粗い面が 1 のままなら、前の結果を毎フレーム捨てている",
        .components = { "R", "G", "B", "重ねた数" },
        .rangeMin = 0.0f,
        .rangeMax = 1.0f,
        .viewMode = RTDebugViewMode::Color,
        .resolve = [](const RenderContext& context, uint32_t, RTDebugSource& out) {
            return ResolveReflectionImage(context, ReflectionDebugImage::History, out);
        })

    RT_DEBUG_CHANNEL_REGISTER(
        .effect = "物の映り込み",
        .stage = "仕上げ",
        .name = "映り込み",
        .description = "ライティングが使う最後の明るさ（面の色と反射の強さを掛ける前）。"
            "A は空の映り込みを置き換える割合（0 = 撃っていない画素・負 = 動く物が映っている画素）",
        .components = { "R", "G", "B", "置き換える割合" },
        .rangeMin = 0.0f,
        .rangeMax = 1.0f,
        .viewMode = RTDebugViewMode::Color,
        .resolve = [](const RenderContext& context, uint32_t, RTDebugSource& out) {
            return ResolveFrameBlackboardImage(context, FrameBlackboard::RTReflection, out);
        })

    namespace
    {
        /// @brief 物の映り込みを使うフレームか
        bool IsReflectionActive()
        {
            return RTReflection::IsEnabledByCVar() && kRTReflectionEffect.IsActive();
        }

        /// @brief 今フレームにレイを撃った効果と、ならす段が読む深度・法線を引く
        /// @return 撃っていなければ nullptr
        RTReflection* FindTracedReflection(const RenderContext& context, RTDenoiseGuides& guides)
        {
            if (!context.cmdList || !IsReflectionActive()) {
                return nullptr;
            }
            RTReflection* reflection = FindRTEffect<RTReflection>(context);
            if (!reflection || !reflection->IsDispatchedThisFrame() || !BuildRTDenoiseGuides(context, guides)) {
                return nullptr;
            }
            return reflection;
        }
    }

    void RTReflectionTracePass::DeclareResources(RenderGraphBuilder& builder, [[maybe_unused]] const RenderContext& context)
    {
        if (!IsReflectionActive()) {
            return;
        }
        builder.Read(FrameBlackboard::SceneDepth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferNormalRoughness, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        // 濡れ跡を付けない動く物の印
        builder.Read(FrameBlackboard::GBufferMotionVector, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        // 当たった面を照らすときの雲の影と、当たらなかったレイが映す空（使わないシーンでは登録されない）
        builder.Read(FrameBlackboard::CloudShadowMap, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::SkySpecular,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }

    void RTReflectionTracePass::Execute(const RenderContext& context)
    {
        if (!context.cmdList || !context.dxCommon || !context.frameViews || !context.frameBlackboard
            || !IsReflectionActive()) {
            return;
        }
        RTReflection* reflection = FindRTEffect<RTReflection>(context);
        const ViewInfo& view = context.frameViews->Get(context.viewSettings.viewType);
        RTDenoiseGuides guides;
        if (!reflection || !view.isValid || !BuildRTDenoiseGuides(context, guides)) {
            return;
        }

        RTReflectionInput input{};
        input.sceneDepthSRV = guides.sceneDepthSRV;
        input.normalRoughnessSRV = guides.normalRoughnessSRV;
        input.invViewProjection = view.invViewProjection;
        input.viewPosition = view.position;
        input.width = static_cast<uint32_t>(context.dxCommon->GetClientWidth());
        input.height = static_cast<uint32_t>(context.dxCommon->GetClientHeight());
        input.viewMatrix = view.viewMatrix;
        input.projection = view.projection;
        input.viewProjection = view.viewProjection;
        input.jitterNdc = view.jitterNdc;
        input.backgroundColor = ResolveViewBackgroundColor(view.camera);
        if (const WaterSurfaceData* water = context.waterSurfaceState; water && water->regionValid != 0) {
            input.waterEnabled = true;
            input.waterHeight = water->waterHeight;
            for (int axis = 0; axis < 2; ++axis) {
                input.waterRegionCenterXZ[axis] = water->regionCenterXZ[axis];
                input.waterRegionHalfExtentXZ[axis] = water->regionHalfExtentXZ[axis];
            }
        }
        input.hitShading = BuildRTHitShadingInput(context);
        input.localLights = BuildRTLocalLightInput(context);
        const DeferredLightingTechnique::WetSurfaceBinding wetSurface =
            DeferredLightingTechnique::ResolveWetSurface(context.waterSurfaceState, context.waterShoreMeshDisplacement);
        if (wetSurface.constants.enabled != 0 && guides.motionVectorSRV.ptr != 0) {
            input.wetSurfaceConstants = context.dxCommon->GetUploadRing().AllocateConstants(wetSurface.constants);
            input.swashWetnessSRV = wetSurface.swashWetness;
            input.motionVectorSRV = guides.motionVectorSRV;
        }

        reflection->Trace(context.cmdList, input);
    }

    void RTReflectionResolvePass::DeclareResources(
        RenderGraphBuilder& builder, [[maybe_unused]] const RenderContext& context)
    {
        if (!IsReflectionActive()) {
            return;
        }
        builder.Read(FrameBlackboard::SceneDepth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferNormalRoughness, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }

    void RTReflectionResolvePass::Execute(const RenderContext& context)
    {
        RTDenoiseGuides guides;
        if (RTReflection* reflection = FindTracedReflection(context, guides)) {
            reflection->Resolve(context.cmdList, guides);
        }
    }

    void RTReflectionTemporalPass::DeclareResources(
        RenderGraphBuilder& builder, [[maybe_unused]] const RenderContext& context)
    {
        if (!IsReflectionActive()) {
            return;
        }
        builder.Read(FrameBlackboard::SceneDepth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferNormalRoughness, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferMotionVector, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }

    void RTReflectionTemporalPass::Execute(const RenderContext& context)
    {
        RTDenoiseGuides guides;
        if (RTReflection* reflection = FindTracedReflection(context, guides)) {
            reflection->Accumulate(context.cmdList, guides);
        }
    }

    void RTReflectionBlurPass::DeclareResources(
        RenderGraphBuilder& builder, [[maybe_unused]] const RenderContext& context)
    {
        if (!IsReflectionActive()) {
            return;
        }
        builder.Read(FrameBlackboard::SceneDepth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferNormalRoughness, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        // 出力は書き終えたらピクセルシェーダの読み取りの状態へ移る
        builder.Write(FrameBlackboard::RTReflection, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

    void RTReflectionBlurPass::Execute(const RenderContext& context)
    {
        RTDenoiseGuides guides;
        RTReflection* reflection = FindTracedReflection(context, guides);
        if (!reflection || !context.frameBlackboard) {
            return;
        }
        reflection->Blur(context.cmdList, guides);
        context.frameBlackboard->SetResource(
            FrameBlackboard::RTReflection, reflection->GetOutputSRV(), &reflection->GetOutput());
    }
}
