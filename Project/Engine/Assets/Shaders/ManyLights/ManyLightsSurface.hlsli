#ifndef MANY_LIGHTS_SURFACE_HLSLI
#define MANY_LIGHTS_SURFACE_HLSLI

// ============================================================
// 大量のライトの照明：画素に写っている面と、ライト 1 灯がその面を照らす明るさ
// （選ぶ段・照らす段・お手本の表示が、同じ値と式を使う）
// ============================================================

#include "../Include/Common/ColorSpace.hlsli"
#include "../Include/Lighting/LightStructures.hlsli"
#include "../Include/Lighting/AreaLightShading.hlsli"
#include "../Include/Lighting/LightGrid.hlsli"
#include "../Include/Lighting/Translucency.hlsli"
#include "../Include/Lighting/WetSurface.hlsli"
#include "../Include/PBR/PBR.hlsli"
#include "../Include/Lighting/ManyLightsTerms.hlsli"

ConstantBuffer<LightCounts> gLightCounts : register(b1);
ConstantBuffer<WetSurfaceConstants> gWetSurface : register(b2);
Texture2D<float> gSceneDepth : register(t0);
Texture2D<float4> gNormalRoughness : register(t1);
Texture2D<float4> gAlbedoAO : register(t2);
Texture2D<float4> gEmissiveMetallic : register(t3);
Texture2D<float4> gGBufferMotion : register(t4);
Texture2D<float4> gSwashWetness : register(t5);
StructuredBuffer<LocalLight> gLocalLights : register(t6);
StructuredBuffer<uint> gLightGridList : register(t7);
StructuredBuffer<uint> gLightGridCells : register(t8);
StructuredBuffer<uint> gLightProfiles : register(t13);
SamplerState gSampler : register(s0);

#include "../Include/Lighting/WetSurfacePixel.hlsli"

/// @brief 画素に写っている、ライトを受ける面
struct LitSurface
{
    float3 position;     // ワールド座標
    float3 normal;       // 法線
    float3 view;         // カメラへの向き
    float3 diffuseColor; // 拡散して返す色
    float3 F0;           // 正面から見た反射率
    float roughness;     // 粗さ（濡れを反映した値）
    float translucency;  // 薄い面の透けの強さ
};

/// @brief 画素に写っている面を読む
/// @return ライトを受ける面があるか（背景と、ライティングしない材質は false）
bool LoadLitSurface(uint2 pixel, out LitSurface surface)
{
    surface = (LitSurface)0;
    const float4 normalRoughness = gNormalRoughness.Load(int3(pixel, 0));
    const float ndcDepth = gSceneDepth.Load(int3(pixel, 0));
    if (normalRoughness.a == 0.0f || IsBackgroundDepth(ndcDepth))
    {
        return false;
    }
    const float3 albedo = gAlbedoAO.Load(int3(pixel, 0)).rgb;
    float metallic;
    DecodeMetallicTranslucency(gEmissiveMetallic.Load(int3(pixel, 0)).a, metallic, surface.translucency);

    surface.position = ReconstructWorldPosition(ManyLightsPixelToNDC(pixel), ndcDepth, gInvViewProj);
    surface.normal = normalize(normalRoughness.rgb * 2.0f - 1.0f);
    surface.view = normalize(gViewPosition - surface.position);
    surface.diffuseColor = albedo * (1.0f - metallic);
    surface.F0 = CalculateF0(albedo, metallic);
    surface.roughness = saturate(normalRoughness.a);
    // 濡れ跡のつや（水面より上の、動かない面だけ）
    if (gWetSurface.enabled != 0 && surface.position.y >= gWetSurface.bottomHeight
        && gGBufferMotion.Load(int3(pixel, 0)).a < 0.5f)
    {
        surface.roughness = ApplyWetRoughness(surface.roughness, SamplePixelWetness(surface.position).y);
    }
    return true;
}

/// @brief ライト 1 灯が面を照らした明るさ（影は含まない）
struct LightRadiance
{
    float3 diffuse;  // 拡散の色を掛ける前
    float3 specular; // つや
};

/// @brief 光が届くライトを求める
bool ArriveLocalLight(LitSurface surface, LocalLight light, out LocalLightSample arrived)
{
    return SampleLocalLight(light, gLightProfiles, surface.position, kLocalLightMinDistance, arrived);
}

LightRadiance ShadeLocalLight(LitSurface surface, LocalLight light, LocalLightSample arrived)
{
    LightRadiance result = (LightRadiance)0;
    const float3 L = arrived.direction;
    // つやとして返した残りが拡散する
    const float3 rest = 1.0f - FresnelSchlick(max(dot(normalize(surface.view + L), surface.view), 0.0f), surface.F0);
    if (arrived.quadShare > 0.0f)
    {
        const AreaLightTables tables = { gAreaLightMatrixIndex, gAreaLightAmplitudeIndex };
        LocalLight quadLight = light;
        if (IsTubeLight(light))
        {
            quadLight = FaceTubeLight(light, surface.position);
        }
        const QuadLighting quad = ShadeQuadLight(tables, gSampler, quadLight, arrived,
            surface.position, surface.normal, surface.view, surface.roughness, surface.F0);
        result.diffuse = rest * quad.diffuse;
        result.specular = quad.specular;
    }
    else
    {
        const float3 radiance = light.color * arrived.attenuation;
        const float sinAngle = min(light.sourceRadius / max(arrived.distance, 1.0e-4f), 0.999f);
        const float cosine = SphereHorizonCosine(dot(surface.normal, L), sinAngle);
        if (cosine > 0.0f)
        {
            result.diffuse = rest * (cosine / PI) * radiance;
            result.specular = SphereLightSpecular(surface.normal, surface.view, L, sinAngle, surface.roughness, surface.F0)
                * radiance;
        }
    }
    if (surface.translucency > 0.0f && LocalLightType(light) != kLightTypeArea)
    {
        result.diffuse += CalculateThinTranslucency(surface.normal, surface.view, L, light.color, arrived.attenuation,
            float3(1.0f, 1.0f, 1.0f), surface.translucency);
    }
    return result;
}

/// @brief 画面に出る明るさ（くじの選ばれやすさに使う）
float LightRadianceWeight(LitSurface surface, LightRadiance radiance)
{
    return Luminance(radiance.diffuse * surface.diffuseColor + radiance.specular);
}

/// @brief 2 枚の絵に書く値の上限（16 ビットの小数に収める）
static const float kMaxManyLights = 65000.0f;

/// @brief 面の色と反射の強さで割った、2 枚の絵に書く値にする
void EncodeManyLights(LitSurface surface, LightRadiance radiance, out float4 diffuse, out float4 specular)
{
    const float3 tint = ManyLightsSpecularTint(
        surface.F0, surface.roughness, saturate(dot(surface.normal, surface.view)));
    diffuse = float4(any(isnan(radiance.diffuse)) ? 0.0f.xxx : clamp(radiance.diffuse, -kMaxManyLights, kMaxManyLights), 1.0f);
    specular = float4(any(isnan(radiance.specular)) ? 0.0f.xxx : clamp(radiance.specular / tint, -kMaxManyLights, kMaxManyLights), 1.0f);
}

#endif // MANY_LIGHTS_SURFACE_HLSLI
