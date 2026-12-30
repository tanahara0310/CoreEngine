// ============================================================
// 大量のライトの照明のお手本：画素に届く全部のライトへ、影のレイを 1 本ずつ撃って照らす
// 届くライトが多い升では、決まった確率で撃つライトを間引き、撃った分をその分明るくする。
// ============================================================

#include "ManyLightsCommon.hlsli"
#include "ManyLightsSurface.hlsli"
#include "ManyLightsShadowRay.hlsli"

RaytracingAccelerationStructure gScene : register(t9);
RWTexture2D<float4> gDiffuseOutput : register(u0);
RWTexture2D<float4> gSpecularOutput : register(u1);

/// @brief 1 フレームに 1 画素が撃つレイの、おおよその上限
static const float kMaxRaysPerPixel = 32.0f;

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
            if (!SampleLocalLight(light, surface.position, kLocalLightMinDistance, arrived))
            {
                continue;
            }
            const LightRadiance radiance = ShadeLocalLight(surface, light, arrived);
            if (!(LightRadianceWeight(surface, radiance) > 0.0f))
            {
                continue;
            }
            const uint2 fixedPoint = WhiteNoiseFixed(pixel, gFrameIndex * kLightGridMaxLights + listIndex);
            if (keepRate < 1.0f && UintToUnitFloat(PcgHash(fixedPoint.y ^ 0x5bd1e995u)) >= keepRate)
            {
                continue;
            }
            const float2 random = float2(UintToUnitFloat(fixedPoint.x), UintToUnitFloat(fixedPoint.y));
            if ((light.flags & kLocalLightCastsShadow) == 0u || IsLightVisible(gScene, tables, receiver, light, random))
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
