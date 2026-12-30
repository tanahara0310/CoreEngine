#ifndef RT_HIT_LOCAL_LIGHTS_HLSLI
#define RT_HIT_LOCAL_LIGHTS_HLSLI

// ============================================================
// レイの当たった面を、点光源・スポット・エリアライトで照らす
// 届く明るさに比例した確率で 1 灯を選び、影のレイを撃つ。
// 鏡のように、選び方のむらがそのまま見える所では、明るい順に何灯かを必ず照らす。
// ============================================================

#include "../Common/ColorSpace.hlsli"
#include "../Common/Sampling.hlsli"
#include "../Lighting/LightGrid.hlsli"
#include "../Lighting/LocalLightSample.hlsli"
#include "../PBR/PBR.hlsli"
#include "RTHitShading.hlsli"
#include "RTTrace.hlsli"

/// @brief ライトの表と、まわり用の格子（番号はヒープ内のインデックス）
struct RTLocalLightTables
{
    uint lightsIndex;  // ライトの表
    uint listIndex;    // 格子に入っているライトの、表の行の番号
    uint cellsIndex;   // 格子の升ごとの、届くライトの印
    uint lightCount;   // 格子に入っているライトの数（0 = 照らさない）
    float3 gridCenter; // 格子の中心
    uint profilesIndex; // 配光の表
};

/// @brief 面に届くライト 1 灯
struct RTLocalLightCandidate
{
    float3 direction;  // 面からライトへの向き
    float distance;    // ライトまでの距離 [m]
    float3 color;      // 色 × 強さ
    float intensity;   // 色に掛ける弱まり方
    float weight;      // 面に届く明るさ（選ぶ確率の元。0 = 無し）
    bool castsShadow;
};

/// @brief keepBrightest のときに、必ず照らす灯の数
static const uint kSureLightCount = 3u;

/// @brief ライトを 1 灯ずつ見ながら選んだ結果
struct RTLocalLightPick
{
    RTLocalLightCandidate brightest[kSureLightCount]; // 明るい順に並べた灯（keepBrightest のときだけ）
    RTLocalLightCandidate picked;                     // 残りから選んだ灯
    float pickedWeightSum;                            // 残りの灯の明るさの合計
    bool keepBrightest;
    uint seed;
};

/// @brief 選ぶ候補に 1 灯を足す
void AddLocalLight(inout RTLocalLightPick pick, LocalLight light, LocalLightSample arrived, float3 normal)
{
    RTLocalLightCandidate candidate;
    candidate.direction = arrived.direction;
    candidate.distance = arrived.distance;
    candidate.color = light.color;
    candidate.intensity = arrived.attenuation;
    candidate.weight = Luminance(light.color) * candidate.intensity * saturate(dot(normal, arrived.direction));
    candidate.castsShadow = (light.flags & kLocalLightCastsShadow) != 0u;
    if (candidate.weight <= 0.0f)
    {
        return;
    }
    // 明るい灯は別に取っておき、押し出された方を残りへ回す
    if (pick.keepBrightest)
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
    pick.pickedWeightSum += candidate.weight;
    pick.seed = PcgHash(pick.seed);
    if (UintToUnitFloat(pick.seed) * pick.pickedWeightSum < candidate.weight)
    {
        pick.picked = candidate;
    }
}

/// @brief 選んだ 1 灯で面を照らす（影のレイを 1 本撃つ）
float3 ShadeWithLocalLight(RaytracingAccelerationStructure scene, RTHitSurface surface, float3 toViewer,
    RTLocalLightCandidate light, float originBias, float coneWidth)
{
    if (light.weight <= 0.0f)
    {
        return float3(0.0f, 0.0f, 0.0f);
    }
    if (light.castsShadow)
    {
        RayDesc ray;
        ray.Origin = surface.position + surface.normal * originBias;
        ray.Direction = light.direction;
        ray.TMin = 0.001f;
        ray.TMax = max(light.distance - 0.01f, ray.TMin);
        if (TraceRTOcclusion(scene, GetHitShadingTables(), ray, kRTInstanceMaskShadowCaster, coneWidth, 0.0f))
        {
            return float3(0.0f, 0.0f, 0.0f);
        }
    }
    return CalculatePBRLighting(surface.normal, toViewer, light.direction, light.color, light.intensity,
        surface.albedo, surface.metallic, surface.roughness, 1.0f);
}

/// @brief レイの当たった面が、点光源・スポット・エリアライトから受けて返す光
/// @param toViewer      面から見る側への向き（レイの向きの逆）
/// @param hitT          レイの当たった距離 [m]
/// @param coneWidth     交点でのレイの広がりの幅 [m]
/// @param keepBrightest true = 明るい順に kSureLightCount 灯を必ず照らし、残りから 1 灯を選ぶ
/// @param pickRest      false = keepBrightest で必ず照らす灯だけにして、残りから選ばない
/// @param seed          乱数の種
float3 ShadeHitLocalLights(RaytracingAccelerationStructure scene, RTLocalLightTables tables, RTHitSurface surface,
    float3 toViewer, float hitT, float coneWidth, bool keepBrightest, bool pickRest, uint seed)
{
    if (!surface.lit)
    {
        return float3(0.0f, 0.0f, 0.0f);
    }
    RTLocalLightPick pick = (RTLocalLightPick)0;
    pick.keepBrightest = keepBrightest;
    pick.seed = seed;

    if (tables.lightCount > 0u)
    {
        StructuredBuffer<LocalLight> lights = ResourceDescriptorHeap[tables.lightsIndex];
        StructuredBuffer<uint> list = ResourceDescriptorHeap[tables.listIndex];
        StructuredBuffer<uint> cells = ResourceDescriptorHeap[tables.cellsIndex];
        StructuredBuffer<uint> profiles = ResourceDescriptorHeap[tables.profilesIndex];
        LightGridCursor cursor = BeginLightGridCell(cells, WorldLightGridCell(tables.gridCenter, surface.position));
        uint listIndex;
        [loop]
        while (NextGridLight(cells, cursor, listIndex))
        {
            const LocalLight light = lights[list[listIndex]];
            LocalLightSample arrived;
            if (SampleLocalLight(light, profiles, surface.position, kLocalLightMinDistance, arrived))
            {
                AddLocalLight(pick, light, arrived, surface.normal);
            }
        }
    }

    const float originBias = max(0.02f, hitT * 1.0e-4f);
    float3 color = float3(0.0f, 0.0f, 0.0f);
    [unroll]
    for (uint i = 0; i < kSureLightCount; ++i)
    {
        color += ShadeWithLocalLight(scene, surface, toViewer, pick.brightest[i], originBias, coneWidth);
    }
    if (pickRest && pick.picked.weight > 0.0f)
    {
        color += ShadeWithLocalLight(scene, surface, toViewer, pick.picked, originBias, coneWidth)
            * (pick.pickedWeightSum / pick.picked.weight);
    }
    return color;
}

#endif // RT_HIT_LOCAL_LIGHTS_HLSLI
