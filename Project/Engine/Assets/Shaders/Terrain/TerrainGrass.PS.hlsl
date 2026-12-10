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
    output.normalRoughness = float4(normalize(input.normalRoughness.xyz) * 0.5f + 0.5f, input.normalRoughness.w);
    output.emissiveMetallic = float4(0.0f, 0.0f, 0.0f, EncodeMetallicTranslucency(0.0f, input.translucency));
    output.motionVector = float4(input.clipCurrent.xy / input.clipCurrent.w - input.clipPrev.xy / input.clipPrev.w, 0.0f, 1.0f);
    return output;
}
