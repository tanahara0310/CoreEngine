// DLSS Ray Reconstruction に渡す手がかりの絵（面の色・映り込みの強さ・法線と粗さ・映り込みの距離）を書く

#include "../Include/Common/DepthReconstruction.hlsli"
#include "../Include/Lighting/Translucency.hlsli"

cbuffer GuideConstants : register(b0)
{
    float4x4 gInvViewProj;
    float3 gCameraPosition;
    uint gHasReflection; // 0 = 映り込みのレイを撃っていない
};

Texture2D<float4> gAlbedo : register(t0);
Texture2D<float4> gNormalRoughness : register(t1);
Texture2D<float4> gEmissiveMetallic : register(t2);
Texture2D<float> gSceneDepth : register(t3);
Texture2D<float4> gReflectionTrace : register(t4); // a = 当たった距離（読み方は RTReflectionCommon.hlsli）

RWTexture2D<float3> gDiffuseAlbedo : register(u0);
RWTexture2D<float3> gSpecularAlbedo : register(u1);
RWTexture2D<float4> gNormalRoughnessOutput : register(u2);
RWTexture2D<float> gSpecularDistance : register(u3);

static const float kFarDistance = 65504.0f;        // 半精度で表せる最大の値
static const float kDielectricReflectance = 0.04f; // 金属でない面の、正面から見た反射率

/// @brief 環境の光が、面で跳ね返って目に届く割合（NVIDIA の Ray Reconstruction の手引きの近似式）
/// @param specularColor 正面から見た反射率
/// @param alpha 粗さの 2 乗
/// @param NoV 法線と、目への向きの内積
float3 EnvironmentReflectance(float3 specularColor, float alpha, float NoV)
{
    NoV = abs(NoV);
    const float4 x = float4(1.0f, NoV, NoV * NoV, NoV * NoV * NoV);
    const float4 y = float4(1.0f, alpha, alpha * alpha, alpha * alpha * alpha);
    const float2x2 biasTop = float2x2(0.99044f, -1.28514f, 1.29678f, -0.755907f);
    const float3x3 biasBottom =
        float3x3(1.0f, 2.92338f, 59.4188f, 20.3225f, -27.0302f, 222.592f, 121.563f, 626.13f, 316.627f);
    const float2x2 scaleTop = float2x2(0.0365463f, 3.32707f, 9.0632f, -9.04756f);
    const float3x3 scaleBottom =
        float3x3(1.0f, 3.59685f, -1.36772f, 9.04401f, -16.3174f, 9.22949f, 5.56589f, 19.7886f, -20.2123f);
    const float bias = dot(mul(biasTop, x.xy), y.xy) * rcp(dot(mul(biasBottom, x.xyw), y.xyw));
    const float scale = dot(mul(scaleTop, x.xy), y.xy) * rcp(dot(mul(scaleBottom, x.xzw), y.xyw));
    // 反射率が 2% より低い面は、光がほとんど跳ね返らない物とみなす
    return mad(specularColor, max(0.0f, scale), max(0.0f, bias * saturate(specularColor.g * 50.0f)));
}

/// @brief 映り込みのレイの結果の a から、当たった距離 [m] を取り出す（撃っていない画素は 0）
float DecodeReflectionDistance(float encoded)
{
    return encoded >= 0.0f ? encoded : (encoded <= -2.0f ? -encoded - 2.0f : 0.0f);
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint2 size;
    gSceneDepth.GetDimensions(size.x, size.y);
    const uint2 pixel = dispatchThreadId.xy;
    if (any(pixel >= size))
    {
        return;
    }

    const float depth = gSceneDepth.Load(int3(pixel, 0));
    const float4 normalRoughness = gNormalRoughness.Load(int3(pixel, 0));
    if (IsBackgroundDepth(depth) || normalRoughness.a <= 0.0f)
    {
        gDiffuseAlbedo[pixel] = 0.5f;
        gSpecularAlbedo[pixel] = 0.0f;
        gNormalRoughnessOutput[pixel] = 0.0f;
        gSpecularDistance[pixel] = kFarDistance;
        return;
    }

    const float3 N = normalize(normalRoughness.rgb * 2.0f - 1.0f);
    const float roughness = saturate(normalRoughness.a);
    const float2 uv = (float2(pixel) + 0.5f) / float2(size);
    const float3 position = ReconstructWorldPosition(ScreenUVToNDC(uv), depth, gInvViewProj);
    const float3 V = normalize(gCameraPosition - position);
    const float3 albedo = gAlbedo.Load(int3(pixel, 0)).rgb;
    float metallic;
    float translucency;
    DecodeMetallicTranslucency(gEmissiveMetallic.Load(int3(pixel, 0)).a, metallic, translucency);

    gDiffuseAlbedo[pixel] = albedo * (1.0f - metallic);
    gSpecularAlbedo[pixel] = EnvironmentReflectance(
        lerp(kDielectricReflectance.xxx, albedo, metallic), roughness * roughness, dot(N, V));
    gNormalRoughnessOutput[pixel] = float4(N, roughness);
    gSpecularDistance[pixel] = gHasReflection != 0u
        ? min(DecodeReflectionDistance(gReflectionTrace.Load(int3(pixel, 0)).a), kFarDistance) : 0.0f;
}
