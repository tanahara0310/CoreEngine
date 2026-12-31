// ============================================================
// 大量のライトの照明のお手本：画素に届く全部のライトへ、影のレイを 1 本ずつ撃って照らす
// 届くライトが多い升では、決まった確率で撃つライトを間引き、撃った分をその分明るくする。
// gReferencePoints が 1 なら、光る面の上の点を 1 つ選び、その点だけの光で照らして重ねる
// （光る面の形の式を使わないので、式の確かめに使う）。
// ============================================================

#include "ManyLightsCommon.hlsli"
#include "ManyLightsSurface.hlsli"
#include "ManyLightsShadowRay.hlsli"

RaytracingAccelerationStructure gScene : register(t9);
RWTexture2D<float4> gDiffuseOutput : register(u0);
RWTexture2D<float4> gSpecularOutput : register(u1);

/// @brief 1 フレームに 1 画素が撃つレイの、おおよその上限
static const float kMaxRaysPerPixel = 32.0f;

/// @brief 光る面の上から選んだ 1 点の光で、面を照らす
/// @param target 選んだ点
LightRadiance ShadeLightPoint(LitSurface surface, LocalLight light, LocalLightSample arrived, float2 random, out float3 target)
{
    LightRadiance result = (LightRadiance)0;
    float3 radiance; // 点の明るさ × 点が受け持つ立体角
    if (arrived.quadShare > 0.0f)
    {
        target = SampleLightPoint(light, surface.position, random);
        if (IsTubeLight(light))
        {
            light = FaceTubeLight(light, surface.position);
        }
        const float3 toTarget = target - surface.position;
        const float distance2 = max(dot(toTarget, toTarget), 1.0e-6f);
        radiance = light.color * (arrived.falloff * saturate(-dot(toTarget, light.direction) * rsqrt(distance2)) / distance2);
        if ((light.flags & kLocalLightHasTexture) != 0u)
        {
            Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(light.emissionIndex)];
            radiance *= image.SampleLevel(gSampler, 1.0f - random, 0.0f).rgb * light.textureScale;
        }
    }
    else
    {
        // 光る球の、見える側の立体角の中から一様に選ぶ
        const float sinAngle = clamp(light.sourceRadius / max(arrived.distance, 1.0e-4f), 1.0e-3f, 0.999f);
        const float cosAngle = sqrt(1.0f - sinAngle * sinAngle);
        const float height = 1.0f - random.x * (1.0f - cosAngle);
        const float side = sqrt(max(1.0f - height * height, 0.0f));
        float3 tangent;
        float3 bitangent;
        BuildOrthonormalBasis(arrived.direction, tangent, bitangent);
        const float3 direction = arrived.direction * height
            + (tangent * cos(random.y * TWO_PI) + bitangent * sin(random.y * TWO_PI)) * side;
        target = surface.position + direction * arrived.distance;
        radiance = light.color * arrived.attenuation * (2.0f * (1.0f - cosAngle) / (sinAngle * sinAngle));
    }

    const float3 L = normalize(target - surface.position);
    const float NdotL = dot(surface.normal, L);
    if (NdotL > 0.0f)
    {
        const float3 F = FresnelSchlick(max(dot(normalize(surface.view + L), surface.view), 0.0f), surface.F0);
        result.diffuse = (1.0f - F) * (NdotL / PI) * radiance;
        result.specular = CookTorranceBRDF(surface.normal, surface.view, L, surface.roughness, surface.F0) * NdotL * radiance;
    }
    return result;
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchThreadId.xy;
    if (any(pixel >= uint2(gWidth, gHeight)))
    {
        return;
    }
    float4 diffuse = 0.0f.xxxx;
    float4 specular = 0.0f.xxxx;
    LitSurface surface;
    if (gLightCounts.gridLightCount != 0u && LoadLitSurface(pixel, surface))
    {
        LightRadiance total = (LightRadiance)0;
        const ShadowReceiver receiver = LoadShadowReceiver(gSceneDepth, pixel, surface.normal);
        const RTSceneTables tables = MakeRTSceneTables(gHitInstanceTableIndex, gHitSubMeshTableIndex);
        const uint cell = ScreenLightGridCell(gLightCounts, surface.position);
        const float keepRate = saturate(kMaxRaysPerPixel / float(max(CountGridLights(gLightGridCells, cell), 1u)));
        LightGridCursor cursor = BeginLightGridCell(gLightGridCells, cell);
        uint listIndex;
        [loop]
        while (NextGridLight(gLightGridCells, cursor, listIndex))
        {
            const LocalLight light = gLocalLights[gLightGridList[listIndex]];
            LocalLightSample arrived;
            if (!ArriveLocalLight(surface, light, arrived))
            {
                continue;
            }
            const uint2 fixedPoint = WhiteNoiseFixed(pixel, gFrameIndex * kLightGridMaxLights + listIndex);
            if (keepRate < 1.0f && UintToUnitFloat(PcgHash(fixedPoint.y ^ 0x5bd1e995u)) >= keepRate)
            {
                continue;
            }
            const float2 random = float2(UintToUnitFloat(fixedPoint.x), UintToUnitFloat(fixedPoint.y));
            float3 target = 0.0f.xxx;
            LightRadiance radiance;
            if (gReferencePoints != 0u)
            {
                radiance = ShadeLightPoint(surface, light, arrived, random, target);
            }
            else
            {
                radiance = ShadeLocalLight(surface, light, arrived);
            }
            if (!(LightRadianceWeight(surface, radiance) > 0.0f))
            {
                continue;
            }
            bool visible = (light.flags & kLocalLightCastsShadow) == 0u;
            if (!visible)
            {
                visible = gReferencePoints != 0u ? IsPointVisible(gScene, tables, receiver, target, LocalLightShadowStart(light))
                    : IsLightVisible(gScene, tables, receiver, light, random);
            }
            if (visible)
            {
                total.diffuse += radiance.diffuse / keepRate;
                total.specular += radiance.specular / keepRate;
            }
        }
        EncodeManyLights(surface, total, diffuse, specular);
    }
    gDiffuseOutput[pixel] = diffuse;
    gSpecularOutput[pixel] = specular;
}
