#ifndef PARTICLE_LIGHTING_HLSLI
#define PARTICLE_LIGHTING_HLSLI

// ============================================================
// 板ポリの粒の「光を受ける」：シーンのライトと空の光を、粒の頂点で求める
// 板には形の法線が無いので、どの向きから来た光も同じに受ける（煙やほこりの見え方）。
// 明るさの単位は、モデルの粒（ModelParticle.PS.hlsl）の平均とそろえる。
// ============================================================

#include "../Include/Common/ShaderMath.hlsli"
#include "../Include/Lighting/LightGrid.hlsli"
#include "../Include/Lighting/LightShadowVolume.hlsli"
#include "../Include/Lighting/LocalLightSample.hlsli"

ConstantBuffer<LightCounts> gLightCounts : register(b0, space8);
ConstantBuffer<SkyAmbientParams> gSkyAmbient : register(b1, space8);
StructuredBuffer<DirectionalLightData> gDirectionalLights : register(t1, space8);
StructuredBuffer<LocalLight> gLocalLights : register(t2, space8);  // 点光源・スポット・エリアの表
StructuredBuffer<uint> gLightGridList : register(t3, space8);      // 画面用の格子に入っているライトの、表の行の番号
StructuredBuffer<uint> gLightGridCells : register(t4, space8);     // 画面用の格子の升ごとの、届くライトの印
StructuredBuffer<uint> gLightProfiles : register(t5, space8);      // 配光の表
StructuredBuffer<float4> gSkyIrradianceSH : register(t6, space8);  // 空の光（SH9）
Texture3D<float4> gLightShadowVolume : register(t0, space8);       // 点光源・スポット・エリアの影の格子
SamplerState gLightShadowVolumeSampler : register(s0, space8);

/// @brief どの向きの光も同じに受ける物が返す割合（ハーフランバートの平均 0.5 ÷ π）
static const float kParticleScatter = 0.5f * INV_PI;

/// @brief 点に届く光を、粒の色へ掛ける明るさにした値
float3 CalculateParticleLight(float3 worldPosition)
{
    float3 local = float3(0.0f, 0.0f, 0.0f);
    LightGridCursor cursor = BeginScreenLightGrid(gLightGridCells, gLightCounts, worldPosition);
    uint listIndex;
    [loop]
    while (NextGridLight(gLightGridCells, cursor, listIndex))
    {
        const LocalLight light = gLocalLights[gLightGridList[listIndex]];
        LocalLightSample arrived;
        if (SampleLocalLight(light, gLightProfiles, worldPosition, kLocalLightMinDistance, arrived))
        {
            local += light.color * arrived.attenuation;
        }
    }
    local *= ReadLightShadowRatio(
        gLightShadowVolume, gLightShadowVolumeSampler, gLightCounts, worldPosition, float3(0.0f, 0.0f, 0.0f));

    float3 directional = float3(0.0f, 0.0f, 0.0f);
    for (uint i = 0u; i < gLightCounts.directionalLightCount; ++i)
    {
        if (gDirectionalLights[i].enabled != 0)
        {
            directional += gDirectionalLights[i].color.rgb * gDirectionalLights[i].intensity;
        }
    }

    // SH9 の 0 次の項は、空の全部の向きの平均
    const float3 sky = gSkyAmbient.enabled != 0
        ? max(gSkyIrradianceSH[0].rgb * 0.282095f, 0.0f) * gSkyAmbient.scale
        : float3(0.0f, 0.0f, 0.0f);
    return (local + directional) * kParticleScatter + sky;
}

#endif // PARTICLE_LIGHTING_HLSLI
