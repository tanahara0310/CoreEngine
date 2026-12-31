#include "pch.h"
#include "RTHitShading.h"

#include <algorithm>
#include <cstring>

#include "Graphics/Atmosphere/AtmosphereManager.h"
#include "Graphics/Cloud/VolumetricCloudManager.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/RayTracing/Effect/RTEffectSet.h"
#include "Graphics/RayTracing/GI/RTDynamicDiffuseGI.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/RayTracing/RTScene.h"
#include "Graphics/Render/FrameBlackboard.h"
#include "Graphics/Render/Pass/RenderPass.h"
#include "Graphics/Shader/CBufferLayout.h"
#include "Graphics/Shader/CBufferReflectionCheck.h"
#include "Graphics/Rain/RainCVars.h"
#include "Graphics/Rain/RainSystem.h"
#include "Math/Vector/Vector4.h"

namespace CoreEngine
{
    namespace {
        /// @brief ヒットシェーディングの定数（Include/RayTracing/RTHitShading.hlsli の RTHitShadingConstants）
        struct RTHitShadingConstants {
            uint32_t hitInstanceTableIndex;
            uint32_t hitSubMeshTableIndex;
            uint32_t directionalLightsIndex;
            uint32_t directionalLightCount;
            uint32_t skyIrradianceSHIndex;
            uint32_t skyAmbientEnabled;
            float skyAmbientScale;
            uint32_t hitShadingEnabled;
            uint32_t skySpecularMapIndex;
            uint32_t skySpecularEnabled;
            uint32_t cloudShadowMapIndex;
            float cloudShadowStrength;
            float cloudShadowRegionCenterXZ[2];
            float cloudShadowRegionSize;
            float cloudShadowAnchorY;
            float cloudShadowEdgeFadeStart;
            uint32_t wetSurfaceEnabled;
            float wetSurfaceBottomHeight;
            float wetSurfaceSamplesPerMeter;
            float wetSurfaceRegion[4];
            Vector4 wetSurfaceTable[kWaterWetnessSampleCount / 4];
            uint32_t ddgiIrradianceIndex;
            uint32_t ddgiDistanceIndex;
            uint32_t ddgiProbeDataIndex;
            uint32_t rainMapIndex;
            Vector2 rainSlope;
            Vector2 rainMapCenter;
            float rainMapHalfExtent;
            float rainWetness;
            float rainWetRoughness;
            float rainWetAlbedoScale;
            uint32_t localLightsIndex;
            uint32_t lightGridListIndex;
            uint32_t lightGridCellsIndex;
            uint32_t lightGridLightCount;
            Vector3 lightGridCenter;
            uint32_t lightProfilesIndex;
            DDGIVolumeGpu ddgiVolume;
        };
        /// @brief 入れ物の中の値を、RTHitShadingConstants の中の位置で並べる
#define RT_HIT_DDGI_FIELD(MEMBER)                                                                   \
        ::CoreEngine::Cb::Field{ ::CoreEngine::Cb::HlslTypeOf<decltype(DDGIVolumeGpu::MEMBER)>::kType, \
            offsetof(RTHitShadingConstants, ddgiVolume) + offsetof(DDGIVolumeGpu, MEMBER),          \
            sizeof(DDGIVolumeGpu::MEMBER), #MEMBER }
        static constexpr Cb::Field kRTHitShadingConstantsFields[] = {
            CB_FIELD(RTHitShadingConstants, hitInstanceTableIndex),
            CB_FIELD(RTHitShadingConstants, hitSubMeshTableIndex),
            CB_FIELD(RTHitShadingConstants, directionalLightsIndex),
            CB_FIELD(RTHitShadingConstants, directionalLightCount),
            CB_FIELD(RTHitShadingConstants, skyIrradianceSHIndex),
            CB_FIELD(RTHitShadingConstants, skyAmbientEnabled),
            CB_FIELD(RTHitShadingConstants, skyAmbientScale),
            CB_FIELD(RTHitShadingConstants, hitShadingEnabled),
            CB_FIELD(RTHitShadingConstants, skySpecularMapIndex),
            CB_FIELD(RTHitShadingConstants, skySpecularEnabled),
            CB_FIELD(RTHitShadingConstants, cloudShadowMapIndex),
            CB_FIELD(RTHitShadingConstants, cloudShadowStrength),
            CB_FIELD(RTHitShadingConstants, cloudShadowRegionCenterXZ),
            CB_FIELD(RTHitShadingConstants, cloudShadowRegionSize),
            CB_FIELD(RTHitShadingConstants, cloudShadowAnchorY),
            CB_FIELD(RTHitShadingConstants, cloudShadowEdgeFadeStart),
            CB_FIELD(RTHitShadingConstants, wetSurfaceEnabled),
            CB_FIELD(RTHitShadingConstants, wetSurfaceBottomHeight),
            CB_FIELD(RTHitShadingConstants, wetSurfaceSamplesPerMeter),
            CB_FIELD(RTHitShadingConstants, wetSurfaceRegion),
            CB_FIELD(RTHitShadingConstants, wetSurfaceTable),
            CB_FIELD(RTHitShadingConstants, ddgiIrradianceIndex),
            CB_FIELD(RTHitShadingConstants, ddgiDistanceIndex),
            CB_FIELD(RTHitShadingConstants, ddgiProbeDataIndex),
            CB_FIELD(RTHitShadingConstants, rainMapIndex),
            CB_FIELD(RTHitShadingConstants, rainSlope),
            CB_FIELD(RTHitShadingConstants, rainMapCenter),
            CB_FIELD(RTHitShadingConstants, rainMapHalfExtent),
            CB_FIELD(RTHitShadingConstants, rainWetness),
            CB_FIELD(RTHitShadingConstants, rainWetRoughness),
            CB_FIELD(RTHitShadingConstants, rainWetAlbedoScale),
            CB_FIELD(RTHitShadingConstants, localLightsIndex),
            CB_FIELD(RTHitShadingConstants, lightGridListIndex),
            CB_FIELD(RTHitShadingConstants, lightGridCellsIndex),
            CB_FIELD(RTHitShadingConstants, lightGridLightCount),
            CB_FIELD(RTHitShadingConstants, lightGridCenter),
            CB_FIELD(RTHitShadingConstants, lightProfilesIndex),
            RT_HIT_DDGI_FIELD(cascadeOriginSpacing),
            RT_HIT_DDGI_FIELD(cascadeScroll),
            RT_HIT_DDGI_FIELD(probeCountX),
            RT_HIT_DDGI_FIELD(probeCountY),
            RT_HIT_DDGI_FIELD(probeCountZ),
            RT_HIT_DDGI_FIELD(cascadeCount),
            RT_HIT_DDGI_FIELD(irradianceTexelSize),
            RT_HIT_DDGI_FIELD(distanceTexelSize),
            RT_HIT_DDGI_FIELD(normalBias),
            RT_HIT_DDGI_FIELD(viewBias),
            RT_HIT_DDGI_FIELD(intensity),
            RT_HIT_DDGI_FIELD(raysPerProbe),
        };
#undef RT_HIT_DDGI_FIELD
        CB_VERIFY_LAYOUT(RTHitShadingConstants, kRTHitShadingConstantsFields);
        CB_BIND_HLSL(RTHitShadingConstants, kRTHitShadingConstantsFields, "RTHitShadingConstants");

        /// @brief このフレームの点光源・スポット・エリアの表と、まわり用の格子を集める（LightGridPass の後に呼ぶ）
        RTLocalLightInput BuildRTLocalLightInput(const RenderContext& context)
        {
            RTLocalLightInput input{};
            const DescriptorAllocator* descriptors = context.dxCommon ? context.dxCommon->GetDescriptorAllocator() : nullptr;
            const LightManager* lights = context.lightManager;
            if (!descriptors || !lights) {
                return input;
            }
            const LightGrid::Set& grid = lights->GetGrid().GetWorld();
            input.lightsIndex = descriptors->GetSRVHeapIndex(lights->GetLocalLightsSRVHandle());
            input.gridListIndex = descriptors->GetSRVHeapIndex(grid.list);
            input.gridCellsIndex = descriptors->GetSRVHeapIndex(grid.cells);
            input.gridCenter = lights->GetGrid().GetWorldCenter();
            input.profilesIndex = descriptors->GetSRVHeapIndex(lights->GetEmissions().GetProfilesSRVHandle());
            const bool isReadable = input.lightsIndex != UINT32_MAX && input.gridListIndex != UINT32_MAX
                && input.gridCellsIndex != UINT32_MAX && input.profilesIndex != UINT32_MAX;
            input.gridLightCount = isReadable ? grid.lightCount : 0u;
            return input;
        }
    }

    RTHitShadingInput BuildRTHitShadingInput(const RenderContext& context)
    {
        RTHitShadingInput input{};
        const DescriptorAllocator* descriptors = context.dxCommon ? context.dxCommon->GetDescriptorAllocator() : nullptr;
        const RTScene* rtScene = context.rtScene;
        if (!descriptors || !rtScene || !rtScene->HasHitShadingTables()) {
            return input;
        }
        input.instanceTableIndex = rtScene->GetHitInstanceTableIndex();
        input.subMeshTableIndex = rtScene->GetHitSubMeshTableIndex();
        input.enabled = (input.instanceTableIndex != UINT32_MAX && input.subMeshTableIndex != UINT32_MAX);

        // DeferredLighting と同じライトの配列（0 番がメインライト）
        if (context.lightManager) {
            input.directionalLightsIndex =
                descriptors->GetSRVHeapIndex(context.lightManager->GetDirectionalLightsSRVHandle());
            if (input.directionalLightsIndex != UINT32_MAX) {
                input.directionalLightCount = (std::min)(
                    context.lightManager->GetLightCount(LightType::Directional),
                    LightManager::GetMaxLightCount(LightType::Directional));
            }
        }

        input.localLights = BuildRTLocalLightInput(context);

        // 空の光（DeferredLighting と同じ有効条件）
        if (auto* atmosphere = context.atmosphereManager) {
            const bool skyAmbientUsable = atmosphere->IsAtmosphereActive()
                && atmosphere->IsSkyAmbientEnabled()
                && atmosphere->IsSkyAmbientReady()
                && atmosphere->GetSkyIrradianceSHSRVHandle().ptr != 0;
            if (skyAmbientUsable) {
                input.skyIrradianceSHIndex = descriptors->GetSRVHeapIndex(atmosphere->GetSkyIrradianceSHSRVHandle());
                input.skyAmbientEnabled = (input.skyIrradianceSHIndex != UINT32_MAX);
                input.skyAmbientScale = atmosphere->GetSkyAmbientScale();

                const bool skySpecularUsable = atmosphere->IsSkySpecularEnabled()
                    && atmosphere->IsSkyEnvironmentReady()
                    && atmosphere->GetSkySpecularSRVHandle().ptr != 0;
                if (skySpecularUsable) {
                    input.skySpecularMapIndex = descriptors->GetSRVHeapIndex(atmosphere->GetSkySpecularSRVHandle());
                    input.skySpecularEnabled = (input.skySpecularMapIndex != UINT32_MAX);
                }
            }
        }

        // 雲の影（DeferredLighting と同じマップと範囲）
        if (auto* clouds = context.volumetricCloudManager; clouds && clouds->AreCloudsActive() && context.frameBlackboard) {
            D3D12_GPU_DESCRIPTOR_HANDLE cloudShadowMap{};
            if (context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::CloudShadowMap, cloudShadowMap)) {
                const CloudShadowShaderConstants& cloudShadow = clouds->GetCloudShadowConstants();
                input.cloudShadowMapIndex = descriptors->GetSRVHeapIndex(cloudShadowMap);
                input.cloudShadowStrength = cloudShadow.sceneStrength;
                input.cloudShadowRegionCenterXZ[0] = cloudShadow.regionCenterX;
                input.cloudShadowRegionCenterXZ[1] = cloudShadow.regionCenterZ;
                input.cloudShadowRegionSize = cloudShadow.regionSizeM;
                input.cloudShadowAnchorY = cloudShadow.anchorWorldY;
                input.cloudShadowEdgeFadeStart = cloudShadow.edgeFadeStart;
            }
        }

        // 濡れ跡（DeferredLighting と同じ表と範囲）
        if (const WaterSurfaceData* surface = context.waterSurfaceState;
            surface && surface->regionValid != 0 && surface->wetness.enabled != 0) {
            input.wetSurface = surface->wetness;
            input.wetSurfaceRegionCenterXZ[0] = surface->regionCenterXZ[0];
            input.wetSurfaceRegionCenterXZ[1] = surface->regionCenterXZ[1];
            input.wetSurfaceRegionHalfExtentXZ[0] = surface->regionHalfExtentXZ[0];
            input.wetSurfaceRegionHalfExtentXZ[1] = surface->regionHalfExtentXZ[1];
        }

        // 雨の濡れ（RainSurfacePass と同じ値）
        if (RainSystem* rain = context.rainSystem; rain && rain->HasWetSurface()) {
            const RainGpu::MapView& map = rain->GetMap().GetView();
            input.rainWetness = rain->GetState().weather.wetness;
            input.rainWetRoughness = RainCVars::WetRoughness.Get();
            input.rainWetAlbedoScale = RainCVars::WetAlbedoScale.Get();
            if (map.enabled != 0) {
                input.rainMapIndex = descriptors->GetSRVHeapIndex(rain->GetMap().GetHeights());
                input.rainSlope = map.slope;
                input.rainMapCenter = map.center;
                input.rainMapHalfExtent = map.halfExtent;
            }
        }

        // 動く光の照り返し（DDGI。このフレームに点を測り終えたときだけ読む）
        if (const RTDynamicDiffuseGI* gi = FindRTEffect<RTDynamicDiffuseGI>(context)) {
            const DDGILightingResources ddgi = gi->GetLightingResources(context.frameNumber);
            if (ddgi.volume.cascadeCount != 0) {
                input.ddgiIrradianceIndex = descriptors->GetSRVHeapIndex(ddgi.irradiance);
                input.ddgiDistanceIndex = descriptors->GetSRVHeapIndex(ddgi.distance);
                input.ddgiProbeDataIndex = descriptors->GetSRVHeapIndex(ddgi.probeData);
                if (input.ddgiIrradianceIndex != UINT32_MAX && input.ddgiDistanceIndex != UINT32_MAX
                    && input.ddgiProbeDataIndex != UINT32_MAX) {
                    input.ddgiVolume = ddgi.volume;
                }
            }
        }
        return input;
    }

    D3D12_GPU_VIRTUAL_ADDRESS UploadRTHitShadingConstants(GraphicsCore& dx, const RTHitShadingInput& input)
    {
        RTHitShadingConstants constants{};
        constants.hitInstanceTableIndex = input.instanceTableIndex;
        constants.hitSubMeshTableIndex = input.subMeshTableIndex;
        constants.directionalLightsIndex = input.directionalLightsIndex;
        constants.directionalLightCount = input.directionalLightCount;
        constants.skyIrradianceSHIndex = input.skyIrradianceSHIndex;
        constants.skyAmbientEnabled = input.skyAmbientEnabled ? 1u : 0u;
        constants.skyAmbientScale = input.skyAmbientScale;
        constants.hitShadingEnabled = input.enabled ? 1u : 0u;
        constants.skySpecularMapIndex = input.skySpecularMapIndex;
        constants.skySpecularEnabled = input.skySpecularEnabled ? 1u : 0u;
        constants.cloudShadowMapIndex = input.cloudShadowMapIndex;
        constants.cloudShadowStrength = input.cloudShadowStrength;
        constants.cloudShadowRegionCenterXZ[0] = input.cloudShadowRegionCenterXZ[0];
        constants.cloudShadowRegionCenterXZ[1] = input.cloudShadowRegionCenterXZ[1];
        constants.cloudShadowRegionSize = input.cloudShadowRegionSize;
        constants.cloudShadowAnchorY = input.cloudShadowAnchorY;
        constants.cloudShadowEdgeFadeStart = input.cloudShadowEdgeFadeStart;
        constants.wetSurfaceEnabled = input.wetSurface.enabled;
        constants.wetSurfaceBottomHeight = input.wetSurface.bottomHeight;
        constants.wetSurfaceSamplesPerMeter = input.wetSurface.samplesPerMeter;
        constants.wetSurfaceRegion[0] = input.wetSurfaceRegionCenterXZ[0];
        constants.wetSurfaceRegion[1] = input.wetSurfaceRegionCenterXZ[1];
        constants.wetSurfaceRegion[2] = input.wetSurfaceRegionHalfExtentXZ[0];
        constants.wetSurfaceRegion[3] = input.wetSurfaceRegionHalfExtentXZ[1];
        static_assert(sizeof(constants.wetSurfaceTable) == sizeof(input.wetSurface.wetness),
            "濡れ跡の表の標本数を C++ と HLSL でそろえる");
        std::memcpy(constants.wetSurfaceTable, input.wetSurface.wetness, sizeof(constants.wetSurfaceTable));
        constants.ddgiIrradianceIndex = input.ddgiIrradianceIndex;
        constants.ddgiDistanceIndex = input.ddgiDistanceIndex;
        constants.ddgiProbeDataIndex = input.ddgiProbeDataIndex;
        constants.ddgiVolume = input.ddgiVolume;
        constants.rainMapIndex = input.rainMapIndex;
        constants.rainSlope = input.rainSlope;
        constants.rainMapCenter = input.rainMapCenter;
        constants.rainMapHalfExtent = input.rainMapHalfExtent;
        constants.rainWetness = input.rainWetness;
        constants.rainWetRoughness = input.rainWetRoughness;
        constants.rainWetAlbedoScale = input.rainWetAlbedoScale;
        constants.localLightsIndex = input.localLights.lightsIndex;
        constants.lightGridListIndex = input.localLights.gridListIndex;
        constants.lightGridCellsIndex = input.localLights.gridCellsIndex;
        constants.lightGridLightCount = input.localLights.gridLightCount;
        constants.lightGridCenter = input.localLights.gridCenter;
        constants.lightProfilesIndex = input.localLights.profilesIndex;
        return dx.GetUploadRing().AllocateConstants(constants);
    }
}
