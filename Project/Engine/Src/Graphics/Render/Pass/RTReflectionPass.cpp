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

namespace CoreEngine
{
    RT_EFFECT_REGISTER(RTReflection,
        .id = "RTReflection",
        .group = nullptr,
        .passes = {
            RTEffectPassDesc::Of<RTReflectionTracePass>(RenderPassPhase::PreLighting, 22),
        })

    RT_DEBUG_EFFECT_REGISTER(kRTReflectionEffect,
        .id = "RTReflection",
        .label = "物の映り込み",
        .cvarPrefix = "r.RTReflection",
        .passNames = { "RTReflectionTrace" },
        .stageLabels = { "トレース" },
        .collect = CollectGameViewDispatch<RTReflection, RTDebugGameViewRow::OnlyDispatched>);

    RT_DEBUG_CHANNEL_REGISTER(
        .effect = "物の映り込み",
        .stage = "トレース",
        .name = "映り込み",
        .description = "画素から鏡の向きへ撃ったレイの明るさ（面の色と反射の強さを掛ける前）。"
            "A は空の映り込みを置き換える割合（0 = 撃っていない画素）",
        .components = { "R", "G", "B", "置き換える割合" },
        .rangeMin = 0.0f,
        .rangeMax = 1.0f,
        .viewMode = RTDebugViewMode::Color,
        .resolve = [](const RenderContext& context, uint32_t, RTDebugSource& out) {
            return ResolveFrameBlackboardImage(context, FrameBlackboard::RTReflection, out);
        })

    void RTReflectionTracePass::DeclareResources(RenderGraphBuilder& builder, [[maybe_unused]] const RenderContext& context)
    {
        if (!RTReflection::IsEnabledByCVar() || !kRTReflectionEffect.IsActive()) {
            return;
        }
        builder.Read(FrameBlackboard::SceneDepth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferNormalRoughness, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        // 当たった面を照らすときの雲の影と、当たらなかったレイが映す空（使わないシーンでは登録されない）
        builder.Read(FrameBlackboard::CloudShadowMap, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::SkySpecular,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        // 出力は書き終えたらピクセルシェーダの読み取りの状態へ移る
        builder.Write(FrameBlackboard::RTReflection, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

    void RTReflectionTracePass::Execute(const RenderContext& context)
    {
        if (!context.cmdList || !context.dxCommon || !context.frameViews || !context.frameBlackboard
            || !RTReflection::IsEnabledByCVar() || !kRTReflectionEffect.IsActive()) {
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

        if (reflection->Trace(context.cmdList, input)) {
            context.frameBlackboard->SetResource(
                FrameBlackboard::RTReflection, reflection->GetOutputSRV(), &reflection->GetOutput());
        }
    }
}
