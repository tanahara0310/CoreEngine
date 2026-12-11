// 地形の草の画素：葉の色・法線・粗さ・透け・動きのベクトルを G バッファへ書く
#include "TerrainGrass.hlsli"
#include "../Include/Lighting/Translucency.hlsli"

struct GrassGBufferOutput
{
    float4 albedoAO : SV_TARGET0;         // rgb = アルベド、a = AO
    float4 normalRoughness : SV_TARGET1;  // rgb = ワールド法線（0〜1 に詰めた値）、a = 粗さ
    float4 emissiveMetallic : SV_TARGET2; // rgb = 発光、a = 金属度（負なら透け）
    float4 motionVector : SV_TARGET3;     // rg = NDC の動き、b = 水面の印（0）、a = 動く物の印（1）
};

GrassGBufferOutput main(GrassVertex input)
{
    GrassGBufferOutput output;
    output.albedoAO = input.colorOcclusion;

    // 葉は中の筋を明るく滑らかに、縁を暗くする。穂は斜めに走る細い毛の筋の明暗と、縁の明るさを付ける
    const float across = input.bladeData.y;
    const float plume = input.bladeData.w;
    const float edge = across * across;
    float shade = lerp(1.05f, 0.82f, edge);
    float roughness = input.normalRoughness.w * lerp(0.85f, 1.05f, edge);
    if (plume > 0.0f)
    {
        const float fiber = 0.5f + 0.5f * sin(across * 9.0f + input.bladeData.z * 70.0f);
        shade = lerp(shade, lerp(0.8f, 1.1f, fiber) * (1.0f + 0.3f * edge), plume);
        roughness = lerp(roughness, input.normalRoughness.w, plume);
    }
    output.albedoAO.rgb *= shade;
    output.normalRoughness = float4(normalize(input.normalRoughness.xyz) * 0.5f + 0.5f, saturate(roughness));
    output.emissiveMetallic = float4(0.0f, 0.0f, 0.0f, EncodeMetallicTranslucency(0.0f, input.bladeData.x));
    output.motionVector = float4(input.clipCurrent.xy / input.clipCurrent.w - input.clipPrev.xy / input.clipPrev.w, 0.0f, 1.0f);
    return output;
}
