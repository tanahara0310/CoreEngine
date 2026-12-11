// ============================================================
// 動く光の照り返し（DDGI）：点からレイを撃って、当たった面の明るさと距離を書く
// 1 スレッド = 1 本のレイ（x = レイの番号 / y = このフレームに測る点の何番目か）。
// 当たった面は DeferredLighting と同じ式で照らし、空の光の拡散の代わりに前のフレームの点の値を使う
// （これで跳ね返りが 2 回目以降も重なる）。空へ抜けたレイは空の明るさを書く。
// 出力 = (明るさ, 距離)。距離が負なら面の裏に当たった（点が物の中に埋まっている手がかり）。
// 使わない点（DDGIProbeState.CS.hlsl が決める）は撃たない。
// ============================================================

#include "../../Include/RayTracing/RTHitShading.hlsli"
#include "../../Include/RayTracing/RTTrace.hlsli"
#include "../../Include/Lighting/DDGISampling.hlsli"

cbuffer DDGIUpdateConstants : register(b0)
{
    float4x4 gRayRotation;   // このフレームのレイの向きの回し方
    uint gUpdateStart;       // このフレームに測る最初の点の通し番号
    uint gUpdateCount;       // このフレームに測る点の数
    uint gTotalProbeCount;   // 全段の点の数
    float gHysteresis;       // 前の値を残す割合
    float gMaxRayDistance;   // レイの長さ [m]
    float gBackfaceRatio;    // 裏に当たったレイがこの割合を超えた点は照り返しを測り直さない
    float gSkyMip;           // 空へ抜けたレイが読む空のキューブマップのミップ
    uint gPad0_;
};

ConstantBuffer<DDGIVolume> gDDGIVolume : register(b1);

RaytracingAccelerationStructure gScene : register(t0);
Texture2D<float4> gDDGIIrradiance : register(t1);
Texture2D<float2> gDDGIDistance : register(t2);
Texture2D<float4> gDDGIProbeData : register(t3);
RWTexture2D<float4> gDDGIRayData : register(u0);
SamplerState gDDGISampler : register(s0);

/// @brief 空の光の拡散の放射照度 / π（大気が無ければ 0）
float3 SkyDiffuseIrradiance(float3 normal)
{
    if (gSkyAmbientEnabled == 0)
    {
        return float3(0.0f, 0.0f, 0.0f);
    }
    StructuredBuffer<float4> skyIrradianceSH = ResourceDescriptorHeap[gSkyIrradianceSHIndex];
    return EvaluateSkyIrradianceSH9(skyIrradianceSH, normal) * gSkyAmbientScale;
}

/// @brief 空へ抜けたレイの明るさ（サーフェス光単位。太陽の円盤は入らない）
float3 SkyRadiance(float3 direction)
{
    if (gSkyAmbientEnabled == 0)
    {
        return float3(0.0f, 0.0f, 0.0f);
    }
    if (gSkySpecularEnabled != 0)
    {
        TextureCube<float4> skyMap = ResourceDescriptorHeap[gSkySpecularMapIndex];
        return skyMap.SampleLevel(gLinearWrap, direction, gSkyMip).rgb * gSkyAmbientScale;
    }
    return SkyDiffuseIrradiance(direction);
}

/// @brief 当たった面にメインライトが届くか（1 = 届く / 0 = 遮られる）
float MainLightVisibility(RTHitSurface surface, float hitT, float coneWidth)
{
    if (gDirectionalLightCount == 0)
    {
        return 1.0f;
    }
    StructuredBuffer<DirectionalLightData> lights = ResourceDescriptorHeap[gDirectionalLightsIndex];
    const DirectionalLightData light = lights[0];
    if (!light.enabled)
    {
        return 1.0f;
    }
    RayDesc ray;
    ray.Origin = surface.position + surface.normal * (0.01f + hitT * 0.001f);
    ray.Direction = normalize(-light.direction);
    ray.TMin = 0.001f;
    ray.TMax = gMaxRayDistance;
    return TraceRTOcclusion(gScene, GetHitShadingTables(), ray, kRTInstanceMaskShadowCaster, coneWidth, 0.0f)
        ? 0.0f : 1.0f;
}

[numthreads(32, 1, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint rayIndex = dispatchThreadId.x;
    const uint slot = dispatchThreadId.y;
    const uint rayCount = gDDGIVolume.raysPerProbe;
    if (rayIndex >= rayCount || slot >= gUpdateCount)
    {
        return;
    }

    uint cascade;
    uint3 storage;
    DDGIProbeFromIndex(gDDGIVolume, (gUpdateStart + slot) % gTotalProbeCount, cascade, storage);
    const uint2 atlasCoord = DDGIProbeAtlasCoord(gDDGIVolume, cascade, storage);
    const float4 probeData = DDGILoadProbeData(gDDGIProbeData, atlasCoord);
    if (!DDGIProbeIsActive(probeData))
    {
        return;
    }
    const int3 grid = DDGIGridFromStorage(gDDGIVolume, cascade, storage);
    const float3 probePosition = DDGIGridPosition(gDDGIVolume, cascade, grid) + probeData.xyz;

    RayDesc ray;
    ray.Origin = probePosition;
    ray.Direction = DDGIRayDirection(rayIndex, rayCount, gRayRotation);
    ray.TMin = 0.0f;
    ray.TMax = gMaxRayDistance;

    // 1 本のレイが受け持つ立体角の広がり（当たった面の画像を粗いミップで読む）
    const float coneSpread = sqrt(12.566370614f / float(rayCount));
    const RTTraceHit hit = TraceRTClosestHit(
        gScene, GetHitShadingTables(), ray, kRTInstanceMaskReflected, 0.0f, coneSpread);

    float4 result;
    if (!hit.hit)
    {
        result = float4(SkyRadiance(ray.Direction), gMaxRayDistance);
    }
    else
    {
        const float coneWidth = coneSpread * hit.hitT;
        const RTHitSurface surface = FetchHitSurface(hit.primitive, ray.Direction, coneWidth);
        if (!hit.frontFace && !surface.thin)
        {
            // 裏に当たった：明るさは数えず、距離を縮めて負で書く
            result = float4(0.0f, 0.0f, 0.0f, -0.2f * hit.hitT);
        }
        else
        {
            RTHitAmbient ambient = SkyRTHitAmbient();
            ambient.skySpecular = false;
            const float4 indirect = DDGISampleIrradiance(
                gDDGIVolume, gDDGIIrradiance, gDDGIDistance, gDDGIProbeData, gDDGISampler,
                surface.position, surface.normal, -ray.Direction);
            if (indirect.a > 0.0f)
            {
                ambient.overrideDiffuse = true;
                ambient.diffuse = lerp(SkyDiffuseIrradiance(surface.normal), indirect.rgb, indirect.a);
            }
            const float visibility = MainLightVisibility(surface, hit.hitT, coneWidth);
            const float3 radiance = ShadeHitSurfaceWithAmbient(
                surface, -ray.Direction, visibility, AboveWaterLighting(), ambient);
            result = float4(radiance, hit.hitT);
        }
    }
    gDDGIRayData[uint2(rayIndex, slot)] = result;
}
