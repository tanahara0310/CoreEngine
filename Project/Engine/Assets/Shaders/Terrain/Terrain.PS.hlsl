// 地形の画素：内側の段が描く所を捨て、画素を高さの図の面まで動かした深度と、地表の材質の色を G バッファへ書く
#include "TerrainSurface.hlsli"

struct TerrainGBufferOutput
{
    float4 albedoAO : SV_TARGET0;         // rgb = アルベド、a = AO
    float4 normalRoughness : SV_TARGET1;  // rgb = ワールド法線（0〜1 に詰めた値）、a = 粗さ
    float4 emissiveMetallic : SV_TARGET2; // rgb = 発光、a = 金属度
    float4 motionVector : SV_TARGET3;     // rg = NDC の動き、b = 水面の印（0）、a = 動く物の印（0）
    float depth : SV_Depth;               // 高さの図の面の深度
};

// 材質の枠が無いときの仮の色（リニア）
static const float3 kGrassColor = float3(0.085f, 0.140f, 0.030f);
static const float3 kDirtColor = float3(0.180f, 0.130f, 0.075f);
static const float3 kRockColor = float3(0.190f, 0.170f, 0.150f);

// 段ごとの色（gDebugMode = 1）
static const float3 kLevelColors[8] = {
    float3(0.80f, 0.20f, 0.20f), float3(0.85f, 0.60f, 0.15f), float3(0.80f, 0.80f, 0.20f), float3(0.25f, 0.75f, 0.25f),
    float3(0.20f, 0.70f, 0.75f), float3(0.25f, 0.35f, 0.85f), float3(0.60f, 0.30f, 0.80f), float3(0.85f, 0.85f, 0.85f),
};

TerrainGBufferOutput main(TerrainVertexOutput input)
{
    // 内側の段の範囲は内側の段が描く
    const uint level = input.level;
    if (level > 0u && IsInsideNestedGridWindow(
        input.worldPosition.xz, GetTerrainLevelOrigin(level - 1u), GetTerrainLevelSize(level - 1u)))
    {
        discard;
    }

    // 深度と動きのベクトルは、視線に沿って高さの図の面まで動かした点で書く
    const float3 normal = ComputeTerrainNormal(input.worldPosition.xz);
    const float3 surfacePosition = ProjectOntoTerrainSurface(
        input.worldPosition, normal, 2.0f * GetTerrainLevelCell(level) + gSampleSpacing);

    float3 albedo;
    float3 shadingNormal = normal;
    float roughness = 0.92f;
    float occlusion = 1.0f;
    if (gMaterialCount > 0u)
    {
        const TerrainSurfaceSample surface = SampleTerrainSurface(surfacePosition, normal);
        albedo = surface.albedo;
        shadingNormal = surface.normal;
        roughness = surface.roughness;
        occlusion = surface.occlusion;
    }
    else
    {
        // 平らな所は草、傾くほど土、急な斜面は岩
        const float flatness = normal.y;
        albedo = lerp(kDirtColor, kGrassColor, smoothstep(0.86f, 0.94f, flatness));
        albedo = lerp(kRockColor, albedo, smoothstep(0.70f, 0.80f, flatness));
    }
    if (gDebugMode == 1u)
    {
        albedo = kLevelColors[min(level, 7u)] * 0.5f;
    }

    TerrainGBufferOutput output;
    output.albedoAO = float4(albedo, occlusion);
    output.normalRoughness = float4(shadingNormal * 0.5f + 0.5f, roughness);
    output.emissiveMetallic = float4(0.0f, 0.0f, 0.0f, 0.0f);
    const float4 clipCurrent = mul(float4(surfacePosition, 1.0f), gViewProjection);
    const float4 clipPrev = mul(float4(surfacePosition, 1.0f), gPrevViewProjection);
    output.motionVector = float4(clipCurrent.xy / clipCurrent.w - clipPrev.xy / clipPrev.w, 0.0f, 0.0f);
    output.depth = saturate(clipCurrent.z / clipCurrent.w);
    return output;
}
