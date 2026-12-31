#include "pch.h"
#include "ManyLightsPass.h"

#include "Camera/View/ViewInfo.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/PostEffect/Effect/PostEffectManager.h"
#include "Graphics/PostEffect/Effect/PostEffectNames.h"
#include "Graphics/PostEffect/Effect/ToneMapping/ToneMapping.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/RayTracing/Debug/RTDebugCollect.h"
#include "Graphics/RayTracing/Debug/RTDebugRegistry.h"
#include "Graphics/RayTracing/Denoise/RTDenoiser.h"
#include "Graphics/RayTracing/Effect/RTEffectRegistry.h"
#include "Graphics/RayTracing/Effect/RTEffectSet.h"
#include "Graphics/RayTracing/ManyLights/ManyLights.h"
#include "Graphics/RayTracing/RTScene.h"
#include "Graphics/Render/FrameBlackboard.h"
#include "Graphics/Render/GBuffer/GBufferManager.h"
#include "Graphics/Render/RenderGraph.h"
#include "Graphics/Render/RenderingTechnique/Lighting/DeferredLightingTechnique.h"

#include <cmath>

namespace CoreEngine
{
    RT_EFFECT_REGISTER(ManyLights,
        .id = "ManyLights",
        .group = nullptr,
        .passes = {
            RTEffectPassDesc::Of<ManyLightsSelectPass>(RenderPassPhase::PreLighting, 26),
            RTEffectPassDesc::Of<ManyLightsTracePass>(RenderPassPhase::PreLighting, 27),
            RTEffectPassDesc::Of<ManyLightsShadePass>(RenderPassPhase::PreLighting, 28),
            RTEffectPassDesc::Of<ManyLightsDenoisePass>(RenderPassPhase::PreLighting, 29),
        })

    RT_DEBUG_EFFECT_REGISTER(kManyLightsEffect,
        .id = "ManyLights",
        .label = "大量のライト",
        .cvarPrefix = "r.ManyLights",
        .passNames = { "ManyLightsSelect", "ManyLightsTrace", "ManyLightsShade", "ManyLightsDenoise" },
        .stageLabels = { "選ぶ", "トレース", "照らす", "ならす" },
        .collect = CollectGameViewDispatch<ManyLights, RTDebugGameViewRow::OnlyDispatched>);

    RT_DEBUG_CHANNEL_REGISTER(
        .effect = "大量のライト",
        .stage = "トレース",
        .name = "届いた割合",
        .description = "選んだライトのうち、影のレイが何にも当たらずに光が届いた割合（明るさで重みを付ける）。"
            "0 に近い所は、選んだライトがどれも物に隠れている",
        .components = { "割合", nullptr, nullptr, nullptr },
        .rangeMin = 0.0f,
        .rangeMax = 1.0f,
        .viewMode = RTDebugViewMode::Mono,
        .resolve = [](const RenderContext& context, uint32_t, RTDebugSource& out) {
            ManyLights* const lights = FindRTEffect<ManyLights>(context);
            if (!lights || !lights->IsDispatchedThisFrame()) {
                return false;
            }
            out.resource = &lights->GetVisibleShare();
            out.srv = lights->GetVisibleShareSRV();
            return true;
        })

    RT_DEBUG_CHANNEL_REGISTER(
        .effect = "大量のライト",
        .stage = "ならす",
        .name = "拡散",
        .description = "点光源・スポット・エリアが影つきで照らした明るさ（面の色を掛ける前）。ならす前の絵は r.ManyLights.Denoise を切って見る",
        .components = { "R", "G", "B", "1 = ライトを受ける面" },
        .rangeMin = 0.0f,
        .rangeMax = 1.0f,
        .viewMode = RTDebugViewMode::Color,
        .resolve = [](const RenderContext& context, uint32_t, RTDebugSource& out) {
            return ResolveFrameBlackboardImage(context, FrameBlackboard::ManyLightsDiffuse, out);
        })

    RT_DEBUG_CHANNEL_REGISTER(
        .effect = "大量のライト",
        .stage = "ならす",
        .name = "つや",
        .description = "点光源・スポット・エリアのつや（反射の強さを掛ける前）。ならす前の絵は r.ManyLights.Denoise を切って見る",
        .components = { "R", "G", "B", "1 = ライトを受ける面" },
        .rangeMin = 0.0f,
        .rangeMax = 1.0f,
        .viewMode = RTDebugViewMode::Color,
        .resolve = [](const RenderContext& context, uint32_t, RTDebugSource& out) {
            return ResolveFrameBlackboardImage(context, FrameBlackboard::ManyLightsSpecular, out);
        })

    bool IsManyLightsActive(const RenderContext& context)
    {
        if (!context.viewSettings.enableRTShadow || !ManyLights::IsEnabledByCVar() || !kManyLightsEffect.IsActive()) {
            return false;
        }
        const ManyLights* manyLights = FindRTEffect<ManyLights>(context);
        return manyLights && manyLights->IsInitialized();
    }

    namespace
    {
        /// @brief 今フレームに照らすライトを選び終えた効果を引く
        /// @return 選んでいなければ nullptr
        ManyLights* FindSelectedLights(const RenderContext& context)
        {
            if (!context.cmdList || !IsManyLightsActive(context)) {
                return nullptr;
            }
            ManyLights* manyLights = FindRTEffect<ManyLights>(context);
            return manyLights->IsDispatchedThisFrame() ? manyLights : nullptr;
        }

        /// @brief 面を読む段が使う G バッファと深度を宣言する
        void DeclareSurfaceReads(RenderGraphBuilder& builder)
        {
            for (const char* name : { FrameBlackboard::SceneDepth, FrameBlackboard::GBufferNormalRoughness,
                     FrameBlackboard::GBufferAlbedoAO, FrameBlackboard::GBufferEmissiveMetallic,
                     FrameBlackboard::GBufferMotionVector }) {
                builder.Read(name, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            }
        }
    }

    void ManyLightsSelectPass::DeclareResources(RenderGraphBuilder& builder, const RenderContext& context)
    {
        if (IsManyLightsActive(context)) {
            DeclareSurfaceReads(builder);
        }
    }

    void ManyLightsSelectPass::Execute(const RenderContext& context)
    {
        RTDenoiseGuides guides;
        if (!context.cmdList || !context.dxCommon || !context.lightManager || !context.gBufferManager
            || !IsManyLightsActive(context) || !BuildRTDenoiseGuides(context, guides)) {
            return;
        }
        const ViewInfo& view = context.frameViews->Get(context.viewSettings.viewType);
        const LightGrid& grid = context.lightManager->GetGrid();

        ManyLightsInput input{};
        input.sceneDepthSRV = guides.sceneDepthSRV;
        input.normalRoughnessSRV = guides.normalRoughnessSRV;
        input.motionVectorSRV = guides.motionVectorSRV;
        input.albedoAOSRV = context.gBufferManager->GetSRVHandle(GBufferManager::Target::AlbedoAO);
        input.emissiveMetallicSRV = context.gBufferManager->GetSRVHandle(GBufferManager::Target::EmissiveMetallic);
        input.localLightsSRV = context.lightManager->GetLocalLightsSRVHandle();
        input.lightGridListSRV = grid.GetScreen().list;
        input.lightGridCellsSRV = grid.GetScreen().cells;
        input.lightProfilesSRV = context.lightManager->GetEmissions().GetProfilesSRVHandle();
        input.lightCounts = grid.GetScreenConstants();
        const DeferredLightingTechnique::WetSurfaceBinding wetSurface =
            DeferredLightingTechnique::ResolveWetSurface(context.waterSurfaceState, context.waterShoreMeshDisplacement);
        input.wetSurfaceConstants = context.dxCommon->GetUploadRing().AllocateConstants(wetSurface.constants);
        input.swashWetnessSRV = wetSurface.swashWetness;
        if (context.rtScene) {
            input.hitTables = context.rtScene->GetHitTableIndices();
        }
        input.invViewProjection = view.invViewProjection;
        input.viewMatrix = view.viewMatrix;
        input.projection = view.projection;
        input.viewPosition = view.position;
        input.jitterNdc = view.jitterNdc;
        if (context.postEffectManager) {
            if (const auto* toneMapping =
                    context.postEffectManager->GetEffect<ToneMapping>(PostEffectNames::ToneMapping)) {
                input.exposureScale = std::exp2(toneMapping->GetFrameExposureEV());
            }
        }
        input.width = static_cast<uint32_t>(context.dxCommon->GetRenderWidth());
        input.height = static_cast<uint32_t>(context.dxCommon->GetRenderHeight());
        FindRTEffect<ManyLights>(context)->Select(context.cmdList, input);
    }

    void ManyLightsTracePass::DeclareResources(RenderGraphBuilder& builder, const RenderContext& context)
    {
        if (IsManyLightsActive(context)) {
            builder.Read(FrameBlackboard::SceneDepth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            builder.Read(FrameBlackboard::GBufferNormalRoughness, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
    }

    void ManyLightsTracePass::Execute(const RenderContext& context)
    {
        if (ManyLights* manyLights = FindSelectedLights(context)) {
            manyLights->Trace(context.cmdList);
        }
    }

    void ManyLightsShadePass::DeclareResources(RenderGraphBuilder& builder, const RenderContext& context)
    {
        if (IsManyLightsActive(context)) {
            DeclareSurfaceReads(builder);
        }
    }

    void ManyLightsShadePass::Execute(const RenderContext& context)
    {
        if (ManyLights* manyLights = FindSelectedLights(context)) {
            manyLights->Shade(context.cmdList);
        }
    }

    void ManyLightsDenoisePass::DeclareResources(RenderGraphBuilder& builder, const RenderContext& context)
    {
        if (IsManyLightsActive(context)) {
            DeclareSurfaceReads(builder);
            // 2 枚とも、書き終えたらピクセルシェーダの読み取りの状態へ移る
            builder.Write(FrameBlackboard::ManyLightsDiffuse, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            builder.Write(FrameBlackboard::ManyLightsSpecular, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
    }

    void ManyLightsDenoisePass::Execute(const RenderContext& context)
    {
        ManyLights* manyLights = FindSelectedLights(context);
        if (!manyLights || !context.frameBlackboard) {
            return;
        }
        manyLights->Denoise(context.cmdList);
        context.frameBlackboard->SetResource(
            FrameBlackboard::ManyLightsDiffuse, manyLights->GetDiffuseSRV(), &manyLights->GetDiffuse());
        context.frameBlackboard->SetResource(
            FrameBlackboard::ManyLightsSpecular, manyLights->GetSpecularSRV(), &manyLights->GetSpecular());
    }
}
