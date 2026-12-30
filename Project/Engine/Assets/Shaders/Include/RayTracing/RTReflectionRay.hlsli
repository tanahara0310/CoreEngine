#ifndef RT_REFLECTION_RAY_HLSLI
#define RT_REFLECTION_RAY_HLSLI

// ============================================================
// 反射の向きへ撃ったレイ 1 本が持ち帰る明るさ
// 画面の段（RTReflection.CS.hlsl）と、半透明の物の描画（RTForwardReflection.hlsli）が使う。
// 当たった面は DeferredLighting と同じ式で照らし、当たらなければ空の色（空が無ければ背景色）を返す。
// ============================================================

#include "RTHitLocalLights.hlsli"
#include "RTHitShading.hlsli"
#include "RTTrace.hlsli"

/// @brief レイの長さのうち、当たった物を空の色へ溶かし始める割合
static const float kDistanceFadeStart = 0.8f;
/// @brief レイ 1 本が受け持つ広がり（反射した光の広がりに対する割合）
static const float kRayLobeShare = 0.25f;
/// @brief 映った物のてかりを広げる粗さ（映す面の粗さに対する倍率）
static const float kHighlightWidening = 2.0f;
/// @brief これより粗さの小さい面では、明るいライトを必ず照らす
static const float kMirrorRoughness = 0.1f;
/// @brief レイが面から起きる量の下限（面の向きとの内積）
static const float kMinRise = 0.001f;
/// @brief 返す明るさの上限（半精度に収める）
static const float kMaxRadiance = 65000.0f;

/// @brief レイ 1 本の結果
struct RTReflectionRayResult
{
    float3 radiance;   // 面に入ってくる光の明るさ
    float hitDistance; // 当たった距離 [m]（当たらなければレイの長さ）
    bool movingHit;    // 動く物に当たった
};

/// @brief 面の下へ潜る向きを、面に沿う所まで起こす
/// @param faceNormal 三角形の面の向き（カメラの側を向く）
float3 LiftAboveFace(float3 direction, float3 faceNormal)
{
    const float rise = dot(direction, faceNormal);
    return (rise < kMinRise) ? normalize(direction + faceNormal * (kMinRise - rise)) : direction;
}

/// @brief 向き direction から届く空の明るさ（サーフェス光単位）
/// @param roughness       レイ 1 本が受け持つ広がりに当たる粗さ（空の画像のぼけに使う）
/// @param backgroundColor 空が無いときに返す色（リニア）
float3 EnvironmentRadiance(float3 direction, float roughness, float3 backgroundColor)
{
    if (gSkyAmbientEnabled == 0)
    {
        return backgroundColor;
    }
    if (gSkySpecularEnabled != 0)
    {
        TextureCube<float4> skySpecularMap = ResourceDescriptorHeap[gSkySpecularMapIndex];
        return skySpecularMap.SampleLevel(
            gLinearWrap, direction, roughness * (kRTHitSkySpecularMipCount - 1.0f)).rgb * gSkyAmbientScale;
    }
    StructuredBuffer<float4> skyIrradianceSH = ResourceDescriptorHeap[gSkyIrradianceSHIndex];
    return EvaluateSkyRadianceSH9(skyIrradianceSH, direction) * gSkyAmbientScale;
}

/// @brief 当たった面にメインライトが届くか（1 = 届く / 0 = 遮られる）
float MainLightVisibility(
    RaytracingAccelerationStructure scene, RTHitSurface surface, float hitT, float coneWidth, float maxRayDistance)
{
    if (gDirectionalLightCount == 0 || !surface.lit)
    {
        return 1.0f;
    }
    StructuredBuffer<DirectionalLightData> lights = ResourceDescriptorHeap[gDirectionalLightsIndex];
    const DirectionalLightData light = lights[0];
    const float3 toLight = normalize(-light.direction);
    if (!light.enabled)
    {
        return 1.0f;
    }
    // 空の光で照らすシーンでは、光に背を向けた面の日向率は色に効かない
    if (gSkyAmbientEnabled != 0 && dot(surface.normal, toLight) <= 0.0f)
    {
        return 1.0f;
    }
    RayDesc ray;
    ray.Origin = surface.position + surface.normal * max(0.02f, hitT * 1.0e-4f);
    ray.Direction = toLight;
    ray.TMin = 0.001f;
    ray.TMax = maxRayDistance;
    return TraceRTOcclusion(scene, GetHitShadingTables(), ray, kRTInstanceMaskShadowCaster, coneWidth, 0.0f)
        ? 0.0f : 1.0f;
}

/// @brief 反射の向きへレイを撃ち、当たった面を照らした明るさを返す
/// @param ray             面から反射の向きへ撃つレイ（TMax = レイの長さ）
/// @param roughness       映す面の粗さ
/// @param coneStart       始点でのレイの広がりの幅 [m]
/// @param coneSpread      1m 進むごとに増える広がりの幅 [m]
/// @param backgroundColor 空が無いときに、当たらなかったレイが返す色（リニア）
/// @param pickRestLights  明るいライトのほかから、くじで 1 灯を選んで影のレイを撃つか
/// @param seed            乱数の種
RTReflectionRayResult TraceReflectionRay(RaytracingAccelerationStructure scene, RayDesc ray,
    float roughness, float coneStart, float coneSpread, float3 backgroundColor, bool pickRestLights, uint seed)
{
    const RTTraceHit hit = TraceRTClosestHit(
        scene, GetHitShadingTables(), ray, kRTInstanceMaskReflected, coneStart, coneSpread);

    RTReflectionRayResult result;
    result.radiance = float3(0.0f, 0.0f, 0.0f);
    result.hitDistance = ray.TMax;
    result.movingHit = false;
    float environmentWeight = 1.0f;
    if (hit.hit)
    {
        const float coneWidth = coneStart + coneSpread * hit.hitT;
        RTHitSurface surface = WetHitSurface(FetchHitSurface(hit.primitive, ray.Direction, coneWidth), 0.0f);
        // 映った物のライトのてかりを、映す面の粗さに合わせて広げる
        surface.roughness = max(surface.roughness, min(roughness * kHighlightWidening, 1.0f));
        result.radiance = ShadeHitSurface(surface, -ray.Direction,
            MainLightVisibility(scene, surface, hit.hitT, coneWidth, ray.TMax), AboveWaterLighting());
        RTLocalLightRays lightRays;
        lightRays.brightestFirst = roughness < kMirrorRoughness || !pickRestLights;
        lightRays.pickRest = pickRestLights;
        lightRays.footprint = 0.0f;
        lightRays.seed = seed;
        result.radiance += ShadeHitLocalLights(scene, surface, -ray.Direction, hit.hitT, coneWidth, lightRays);
        // レイの長さの終わりに近い当たりは空の色へ溶かす
        environmentWeight = smoothstep(ray.TMax * kDistanceFadeStart, ray.TMax, hit.hitT);
        result.hitDistance = hit.hitT;
        result.movingHit = surface.moving || IsRTHitMoving(GetHitShadingTables(), hit.primitive);
    }
    if (environmentWeight > 0.0f)
    {
        result.radiance = lerp(result.radiance,
            EnvironmentRadiance(ray.Direction, roughness * sqrt(kRayLobeShare), backgroundColor), environmentWeight);
    }
    result.radiance = clamp(result.radiance, 0.0f, kMaxRadiance);
    return result;
}

#endif // RT_REFLECTION_RAY_HLSLI
