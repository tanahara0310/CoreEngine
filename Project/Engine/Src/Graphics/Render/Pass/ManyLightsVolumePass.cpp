#include "pch.h"
#include "ManyLightsVolumePass.h"
#include "ManyLightsPass.h"

#include "Camera/View/ViewInfo.h"
#include "Graphics/Fog/FogManager.h"
#include "Graphics/Fog/Volumetric/VolumetricFogCVars.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Rain/RainSystem.h"
#include "Graphics/RayTracing/Debug/RTDebugCollect.h"
#include "Graphics/RayTracing/Debug/RTDebugRegistry.h"
#include "Graphics/RayTracing/Effect/RTEffectRegistry.h"
#include "Graphics/RayTracing/Effect/RTEffectSet.h"
#include "Graphics/RayTracing/ManyLights/ManyLightsVolume.h"
#include "Graphics/RayTracing/RTScene.h"
#include "Graphics/Render/FrameBlackboard.h"
#include "Graphics/Render/RenderGraph.h"
#include "Graphics/Render/RenderManager.h"

namespace CoreEngine
{
    RT_EFFECT_REGISTER(ManyLightsVolume,
        .id = "ManyLightsVolume",
        .group = nullptr,
        .passes = {
            RTEffectPassDesc::Of<ManyLightsVolumePass>(RenderPassPhase::PreLighting, 21),
        })

    RT_DEBUG_EFFECT_REGISTER(kManyLightsVolumeEffect,
        .id = "ManyLightsVolume",
        .label = "大量のライト（霧と半透明の影）",
        .cvarPrefix = "r.ManyLights.Volume",
        .passNames = { "ManyLightsVolume" },
        .stageLabels = { "影の格子" },
        .collect = CollectGameViewDispatch<ManyLightsVolume, RTDebugGameViewRow::OnlyDispatched>);

    namespace
    {
        /// @brief このフレームの霧が、点光源・スポット・エリアの影を読むか
        bool IsReadByFog(const RenderContext& context)
        {
            return context.fogManager && context.fogManager->IsVolumetricRequested()
                && VolumetricFogCVars::LocalLights.Get();
        }

        /// @brief このフレームに影の格子を作るか
        bool IsVolumeRequested(const RenderContext& context)
        {
            if (!ManyLightsVolume::IsEnabledByCVar() || !context.lightManager
                || context.lightManager->GetGrid().GetScreenConstants().gridLightCount == 0
                || !IsManyLightsActive(context) || !kManyLightsVolumeEffect.IsActive()) {
                return false;
            }
            return IsReadByFog(context)
                || (context.renderManager && context.renderManager->HasLitForwardItems())
                || (context.rainSystem && context.rainSystem->IsRaining());
        }
    }

    void ManyLightsVolumePass::DeclareResources(RenderGraphBuilder& builder, const RenderContext& context)
    {
        if (IsVolumeRequested(context)) {
            builder.Read(FrameBlackboard::SceneDepth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
    }

    void ManyLightsVolumePass::Execute(const RenderContext& context)
    {
        ManyLightsVolume* const volume = FindRTEffect<ManyLightsVolume>(context);
        if (!context.cmdList || !context.dxCommon || !context.frameViews || !context.frameBlackboard || !volume
            || !IsVolumeRequested(context)) {
            return;
        }
        LightManager& lights = *context.lightManager;
        const LightGrid& grid = lights.GetGrid();

        ManyLightsVolumeInput input{};
        input.view = &context.frameViews->Get(context.viewSettings.viewType);
        if (!context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::SceneDepth, input.sceneDepthSRV)) {
            return;
        }
        input.localLightsSRV = lights.GetLocalLightsSRVHandle();
        input.lightGridListSRV = grid.GetScreen().list;
        input.lightGridCellsSRV = grid.GetScreen().cells;
        input.lightProfilesSRV = lights.GetEmissions().GetProfilesSRVHandle();
        input.lightCounts = grid.GetScreenConstants();
        if (context.rtScene) {
            input.hitTables = context.rtScene->GetHitTableIndices();
        }
        input.distance = IsReadByFog(context) ? VolumetricFogCVars::Distance.Get() : 0.0f;
        input.width = static_cast<uint32_t>(context.dxCommon->GetRenderWidth());
        input.height = static_cast<uint32_t>(context.dxCommon->GetRenderHeight());
        if (volume->Build(context.cmdList, input)) {
            lights.SetShadowVolume(volume->GetSRV(), volume->GetLightCounts());
        }
    }
}
