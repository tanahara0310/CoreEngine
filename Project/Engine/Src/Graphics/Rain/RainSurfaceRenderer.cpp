#include "pch.h"
#include "RainSurfaceRenderer.h"

#include "Camera/View/ViewInfo.h"
#include "Camera/View/ViewRays.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/Rain/RainCVars.h"
#include "Graphics/Rain/RainGpuTypes.h"
#include "Graphics/Rain/RainMap.h"
#include "Graphics/Rain/RainSystem.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Water/WaterSurfaceData.h"
#include "Math/IntegerMath.h"

namespace CoreEngine
{
    namespace
    {
        constexpr uint32_t kGroupSize = 8; ///< 1 グループが受け持つ画素の 1 辺（RainSurface.CS.hlsl と同じ値）

        namespace SurfaceBind {
            enum Slot : size_t {
                RainSurfaceConstants, gWetSurface, gRainMapView, gSceneDepth, gMotionVector, gSwashWetness, gRainMap,
                gRainGround, gPuddleVolumes, gRainRipples,
                gAlbedoAO, gNormalRoughness, gEmissiveMetallic, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "RainSurfaceConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gWetSurface",          ShaderBindingType::CBV, BindingUsage::Required },
                { "gRainMapView",         ShaderBindingType::CBV, BindingUsage::Required },
                { "gSceneDepth",          ShaderBindingType::SRV, BindingUsage::Required },
                { "gMotionVector",        ShaderBindingType::SRV, BindingUsage::Required },
                { "gSwashWetness",        ShaderBindingType::SRV, BindingUsage::Required },
                { "gRainMap",             ShaderBindingType::SRV, BindingUsage::Required },
                { "gRainGround",          ShaderBindingType::SRV, BindingUsage::Required },
                { "gPuddleVolumes",       ShaderBindingType::SRV, BindingUsage::Required },
                { "gRainRipples",         ShaderBindingType::SRV, BindingUsage::Required },
                { "gAlbedoAO",            ShaderBindingType::UAV, BindingUsage::Required },
                { "gNormalRoughness",     ShaderBindingType::UAV, BindingUsage::Required },
                { "gEmissiveMetallic",    ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }
    }

    bool RainSurfaceRenderer::Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms)
    {
        graphics_ = graphics;
        puddleVolumes_.Initialize(*graphics_, RainGpu::kMaxPuddleVolumes, "Rain_PuddleVolumes");
        RootSignatureConfig config;
        config.ConfigureSampler("gSampler", SamplerConfig::LinearClamp());
        config.ConfigureSampler("gRainMapSampler", SamplerConfig::Linear());
        return pass_.Create(graphics_->GetDevice(), *shaderPrograms, L"Engine/Assets/Shaders/Rain/RainSurface.CS.hlsl",
            "RainSurface", config, SurfaceBind::kDecls, SurfaceBind::Count);
    }

    void RainSurfaceRenderer::Render(ID3D12GraphicsCommandList* cmdList, const ViewInfo& view, const RainState& state,
        const RainSurfaceInput& input)
    {
        const GBufferMaterialTargets& targets = input.targets;
        if (!cmdList || !input.map || targets.width == 0 || targets.height == 0) {
            return;
        }
        const ViewRays rays =
            ViewRays::Build(view.viewMatrix, view.projection, view.position, targets.width, targets.height);
        RainGpu::SurfaceConstants constants;
        constants.rayOrigin = rays.rayOrigin;
        constants.rayStepX = rays.rayStepX;
        constants.rayStepY = rays.rayStepY;
        constants.width = targets.width;
        constants.height = targets.height;
        constants.cameraPosition = view.position;
        constants.projectionZW = { view.projection.m[2][2], view.projection.m[3][2] };
        constants.amount = state.weather.amount;
        constants.time = state.weather.time;
        constants.wetness = state.weather.wetness;
        constants.wetRoughness = RainCVars::WetRoughness.Get();
        constants.wetAlbedoScale = RainCVars::WetAlbedoScale.Get();
        constants.puddleShare = RainCVars::PuddleAmount.Get() * state.weather.puddles;
        constants.puddleSize = RainCVars::PuddleSize.Get();
        constants.puddleRoughness = RainCVars::PuddleRoughness.Get();
        constants.puddleVolumeCount = puddleVolumes_.Set(input.puddleVolumes);
        constants.debugView = static_cast<uint32_t>(RainCVars::DebugView.Get());
        if (input.water && input.water->regionValid != 0) {
            constants.waterEnabled = 1;
            constants.waterHeight = input.water->waterHeight;
            constants.waterRegion = { input.water->regionCenterXZ[0], input.water->regionCenterXZ[1],
                input.water->regionHalfExtentXZ[0], input.water->regionHalfExtentXZ[1] };
        }

        pass_.Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = pass_.bindings;
        binder.Set(table[SurfaceBind::RainSurfaceConstants], graphics_->GetUploadRing().AllocateConstants(constants));
        binder.Set(table[SurfaceBind::gWetSurface], input.shoreWetness);
        binder.Set(table[SurfaceBind::gRainMapView],
            graphics_->GetUploadRing().AllocateConstants(input.map->GetView()));
        binder.Set(table[SurfaceBind::gRainMap], input.map->GetHeights());
        binder.Set(table[SurfaceBind::gRainGround], input.map->GetGround());
        binder.Set(table[SurfaceBind::gPuddleVolumes], puddleVolumes_.Srv());
        binder.Set(table[SurfaceBind::gRainRipples], input.ripples);
        binder.Set(table[SurfaceBind::gSceneDepth], targets.sceneDepth);
        binder.Set(table[SurfaceBind::gMotionVector], targets.motionVector);
        // 使わないときも結ぶ（定数の swashEnabled が 0 なので読まない）
        binder.Set(table[SurfaceBind::gSwashWetness],
            input.swashWetness.ptr != 0 ? input.swashWetness : targets.motionVector);
        binder.Set(table[SurfaceBind::gAlbedoAO], targets.albedoAO);
        binder.Set(table[SurfaceBind::gNormalRoughness], targets.normalRoughness);
        binder.Set(table[SurfaceBind::gEmissiveMetallic], targets.emissiveMetallic);
        binder.ValidateBeforeDraw(table);
        cmdList->Dispatch(DivRoundUp(targets.width, kGroupSize), DivRoundUp(targets.height, kGroupSize), 1);
    }
}
