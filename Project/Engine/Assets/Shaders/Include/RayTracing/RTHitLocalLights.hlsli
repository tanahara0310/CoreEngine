#ifndef RT_HIT_LOCAL_LIGHTS_HLSLI
#define RT_HIT_LOCAL_LIGHTS_HLSLI

// ============================================================
// レイの当たった面を、点光源・スポット・エリアライトで照らす
// ライトの表とまわり用の格子は RTHitShadingConstants から読む。
// 届く明るさに比例した確率で 1 灯を選び、影のレイを撃つ。
// 鏡のように、選び方のむらがそのまま見える所では、明るい順に何灯かへ必ず撃つ。
// ============================================================

#include "../Common/ColorSpace.hlsli"
#include "../Common/Sampling.hlsli"
#include "../Lighting/LightGrid.hlsli"
#include "../Lighting/LocalLightSample.hlsli"
#include "../PBR/PBR.hlsli"
#include "RTHitShading.hlsli"
#include "RTTrace.hlsli"

/// @brief brightestFirst のときに、必ず影のレイを撃つ灯の数
static const uint kSureLightCount = 3u;
/// @brief 面をライトから離す距離の、ライトの届く距離に対する割合の上限
static const float kMaxReceiverPush = 0.25f;

/// @brief どのライトへ影のレイを撃つか
struct RTLocalLightRays
{
    bool brightestFirst; // 明るい順に kSureLightCount 灯へ必ず撃つ
    bool pickRest;       // 残りからくじで 1 灯を選んで撃つ（false なら、残りは必ず撃つ灯の影の割合で照らす）
    float footprint;     // 当たった面のうち、レイ 1 本が受け持つ範囲の半径 [m]（0 = 点として照らす）
    uint seed;           // 乱数の種
};

/// @brief 明るい順の何灯かだけに影のレイを撃つ（ならさない画像で使う）
RTLocalLightRays BrightestLocalLightRays()
{
    RTLocalLightRays rays;
    rays.brightestFirst = true;
    rays.pickRest = false;
    rays.footprint = 0.0f;
    rays.seed = 0u;
    return rays;
}

/// @brief 面に届くライト 1 灯
struct RTLocalLightCandidate
{
    float3 target;     // 影のレイを撃つ先（ライトの上の点）
    float3 direction;  // 面からライトへの向き
    float3 color;      // 色 × 強さ
    float intensity;   // color に掛ける弱まり方
    float3 irradiance; // 面に届く明るさ
    float weight;      // 面に届く明るさの輝度（選ぶ確率の元。0 = 無し）
    bool castsShadow;
    float shadowStart; // 影のレイを光源の手前で止める距離 [m]
};

/// @brief ライトを 1 灯ずつ見ながら選んだ結果
struct RTLocalLightPick
{
    RTLocalLightCandidate brightest[kSureLightCount]; // 明るい順に並べた灯（brightestFirst のときだけ）
    RTLocalLightCandidate picked;                     // 残りから選んだ灯
    float3 restIrradiance;                            // 残りの灯が面に届ける明るさの合計
    float restWeight;                                 // 残りの灯の weight の合計
    uint seed;
};

/// @brief ライトの届き方を求める点
/// @details レイ 1 本が受け持つ範囲より近いライトは、その半径だけ離れた所にあるとみなす。
///          面が受け取る光の合計を変えずに、狭く明るい所へ当たったレイだけが飛び抜けて明るくなるのを抑える
float3 LocalLightReceiver(LocalLight light, RTHitSurface surface, float footprint)
{
    const float height = dot(light.position - surface.position, surface.normal);
    const float wanted = min(footprint, light.range * kMaxReceiverPush);
    return surface.position - surface.normal * (height > 0.0f ? max(wanted - height, 0.0f) : 0.0f);
}

/// @brief 選ぶ候補に 1 灯を足す
void AddLocalLight(inout RTLocalLightPick pick, RTLocalLightCandidate candidate, bool brightestFirst)
{
    // 明るい灯は別に取っておき、押し出された方を残りへ回す
    if (brightestFirst)
    {
        [unroll]
        for (uint i = 0; i < kSureLightCount; ++i)
        {
            if (candidate.weight > pick.brightest[i].weight)
            {
                const RTLocalLightCandidate previous = pick.brightest[i];
                pick.brightest[i] = candidate;
                candidate = previous;
            }
        }
    }
    if (candidate.weight <= 0.0f)
    {
        return;
    }
    pick.restIrradiance += candidate.irradiance;
    pick.restWeight += candidate.weight;
    pick.seed = PcgHash(pick.seed);
    if (UintToUnitFloat(pick.seed) * pick.restWeight < candidate.weight)
    {
        pick.picked = candidate;
    }
}

/// @brief 面とライトの間に、光をさえぎる物が無いか
bool IsLocalLightVisible(RaytracingAccelerationStructure scene, RTHitSurface surface, RTLocalLightCandidate light,
    float originBias, float coneWidth)
{
    if (!light.castsShadow)
    {
        return true;
    }
    RayDesc ray;
    ray.Origin = surface.position + surface.normal * originBias;
    const float3 toTarget = light.target - ray.Origin;
    const float targetDistance = length(toTarget);
    ray.Direction = toTarget / max(targetDistance, 1.0e-4f);
    ray.TMin = 0.001f;
    ray.TMax = max(targetDistance - light.shadowStart, ray.TMin);
    return !TraceRTOcclusion(scene, GetHitShadingTables(), ray, kRTInstanceMaskShadowCaster, coneWidth, 0.0f);
}

/// @brief レイの当たった面が、点光源・スポット・エリアライトから受けて返す光
/// @param surface   濡れた面の値にした面（WetHitSurface）
/// @param toViewer  面から見る側への向き（レイの向きの逆）
/// @param hitT      レイの当たった距離 [m]
/// @param coneWidth 交点でのレイの広がりの幅 [m]
float3 ShadeHitLocalLights(RaytracingAccelerationStructure scene, RTHitSurface surface, float3 toViewer,
    float hitT, float coneWidth, RTLocalLightRays rays)
{
    if (!surface.lit || gHitLightGridLightCount == 0u)
    {
        return float3(0.0f, 0.0f, 0.0f);
    }
    RTLocalLightPick pick = (RTLocalLightPick)0;
    pick.seed = rays.seed;

    StructuredBuffer<LocalLight> lights = ResourceDescriptorHeap[gHitLocalLightsIndex];
    StructuredBuffer<uint> list = ResourceDescriptorHeap[gHitLightGridListIndex];
    StructuredBuffer<uint> cells = ResourceDescriptorHeap[gHitLightGridCellsIndex];
    StructuredBuffer<uint> profiles = ResourceDescriptorHeap[gHitLightProfilesIndex];
    LightGridCursor cursor = BeginLightGridCell(cells, WorldLightGridCell(gHitLightGridCenter, surface.position));
    uint listIndex;
    [loop]
    while (NextGridLight(cells, cursor, listIndex))
    {
        const LocalLight light = lights[list[listIndex]];
        const float3 receiver = LocalLightReceiver(light, surface, rays.footprint);
        LocalLightSample arrived;
        if (!SampleLocalLight(light, profiles, receiver, kLocalLightMinDistance, arrived))
        {
            continue;
        }
        RTLocalLightCandidate candidate;
        candidate.target = receiver + arrived.direction * arrived.distance;
        candidate.direction = arrived.direction;
        candidate.color = light.color;
        candidate.intensity = arrived.attenuation;
        candidate.irradiance = light.color * (arrived.attenuation * saturate(dot(surface.normal, arrived.direction)));
        candidate.weight = Luminance(candidate.irradiance);
        candidate.castsShadow = (light.flags & kLocalLightCastsShadow) != 0u;
        candidate.shadowStart = LocalLightShadowStart(light);
        if (candidate.weight > 0.0f)
        {
            AddLocalLight(pick, candidate, rays.brightestFirst);
        }
    }

    const float originBias = max(0.02f, hitT * 1.0e-4f);
    float3 color = float3(0.0f, 0.0f, 0.0f);
    float sureWeight = 0.0f;
    float visibleWeight = 0.0f;
    [unroll]
    for (uint i = 0; i < kSureLightCount; ++i)
    {
        const RTLocalLightCandidate light = pick.brightest[i];
        if (light.weight <= 0.0f)
        {
            continue;
        }
        sureWeight += light.weight;
        if (IsLocalLightVisible(scene, surface, light, originBias, coneWidth))
        {
            visibleWeight += light.weight;
            color += CalculatePBRLighting(surface.normal, toViewer, light.direction, light.color, light.intensity,
                surface.albedo, surface.metallic, surface.roughness, 1.0f);
        }
    }
    if (!rays.pickRest)
    {
        // 残りの灯は、必ず撃つ灯のうち届いた光の割合だけ見えているとみなす
        return color + pick.restIrradiance * surface.albedo * ((1.0f - surface.metallic) * INV_PI
            * visibleWeight / max(sureWeight, 1.0e-30f));
    }
    if (pick.picked.weight > 0.0f && IsLocalLightVisible(scene, surface, pick.picked, originBias, coneWidth))
    {
        color += CalculatePBRLighting(surface.normal, toViewer, pick.picked.direction, pick.picked.color,
            pick.picked.intensity, surface.albedo, surface.metallic, surface.roughness, 1.0f)
            * (pick.restWeight / pick.picked.weight);
    }
    return color;
}

#endif // RT_HIT_LOCAL_LIGHTS_HLSLI
