// ============================================================
// 大量のライトの照明：残ったざらつきを、同じ面のまわりの画素とならして仕上げる
// ざらつきが見えない画素はそのまま写す。ならす半径は、ざらつきが大きいほど、重ねた数が少ないほど広げる。
// 出力 = 拡散（面の色を掛ける前）と、つや（反射の強さを掛ける前）の 2 枚。
// ============================================================

#include "ManyLightsCommon.hlsli"
#include "ManyLightsDenoise.hlsli"

StructuredBuffer<uint> gTiles : register(t0);
Texture2D<float4> gDiffuseHistory : register(t1);  // rgb = 明るさ / a = 重ねた数
Texture2D<float4> gSpecularHistory : register(t2);
Texture2D<float4> gDeviation : register(t3);       // xy = 1 フレームぶんの明るさのばらつき（拡散・つや）
Texture2D<uint> gHistoryGuide : register(t4);      // 法線と奥行き（PackHistoryGuide）
Texture2D<float4> gNormalRoughness : register(t5);
RWTexture2D<float4> gDiffuseOutput : register(u0);
RWTexture2D<float4> gSpecularOutput : register(u1);

/// @brief まわりから読む画素の数
static const uint kTapCount = 10u;
/// @brief ざらつき（明るさに対する割合）がこれより小さい画素はならさない・これより大きい画素は半径を上限にする
static const float2 kNoiseRange = float2(0.01f, 0.12f);
/// @brief 重ねた数がこれより少ない画素は、半径を広げる
static const float kSettledFrames = 6.0f;
/// @brief 同じ面とみなす、面の高さの差（カメラからの距離に対する割合）
static const float kPlaneTolerance = 0.004f;
/// @brief 明るさの差を、ざらつきのせいとみなす幅（ざらつきに対する倍率）
static const float kLuminanceTolerance = 3.0f;

/// @brief ざらつきから、ならす半径の割合（0～1）を求める
float RadiusScale(float noise, float luminance, float frames)
{
    const float relative = noise / max(luminance, 0.003f * gMinLightWeight);
    const float amount = saturate((relative - kNoiseRange.x) / (kNoiseRange.y - kNoiseRange.x));
    return amount * lerp(1.0f, 0.6f, saturate(frames / kSettledFrames));
}

[numthreads(8, 8, 1)]
void main(uint3 groupId : SV_GroupID, uint3 groupThreadId : SV_GroupThreadID)
{
    uint2 pixel;
    if (!GetLitTilePixel(gTiles, groupId.xy, groupThreadId.xy, pixel))
    {
        return;
    }
    const float4 diffuse = gDiffuseHistory.Load(int3(pixel, 0));
    const float4 specular = gSpecularHistory.Load(int3(pixel, 0));
    if (diffuse.a <= 0.0f)
    {
        gDiffuseOutput[pixel] = 0.0f.xxxx;
        gSpecularOutput[pixel] = 0.0f.xxxx;
        return;
    }
    gDiffuseOutput[pixel] = float4(max(diffuse.rgb, 0.0f), 1.0f);
    gSpecularOutput[pixel] = float4(max(specular.rgb, 0.0f), 1.0f);

    // 重ねた平均に残っているざらつき
    const float2 frames = float2(diffuse.a, specular.a);
    const float2 noise = gDeviation.Load(int3(pixel, 0)).xy / sqrt(frames);
    const float2 luminance = float2(Luminance(diffuse.rgb), Luminance(specular.rgb));
    const float2 radii = gSpatialRadius * float2(
        RadiusScale(noise.x, luminance.x, frames.x), RadiusScale(noise.y, luminance.y, frames.y));
    const float radius = max(radii.x, radii.y);
    if (radius < 0.5f)
    {
        return;
    }

    const float roughness = gNormalRoughness.Load(int3(pixel, 0)).a;
    float3 normal;
    float viewDepth;
    UnpackHistoryGuide(gHistoryGuide.Load(int3(pixel, 0)), normal, viewDepth);
    const float3 viewRay = ManyLightsViewRay(float2(pixel));
    const float planeScale = 1.0f / (kPlaneTolerance * max(length(viewRay) * viewDepth, 1.0e-4f));
    // 面からの高さ = 奥行き × (視線と法線の内積) - 面の位置。内積は画素の位置の 1 次式になる
    const float planeRay = dot(normal, viewRay);
    const float2 planeRayStep = float2(dot(normal, gRayStepX), dot(normal, gRayStepY));
    const float planePosition = planeRay * viewDepth;
    // つやは、粗さの小さい面ほど法線の違いに厳しくする
    const float specularNormalPower = lerp(256.0f, 32.0f, saturate(roughness * 2.0f));
    const float2 luminanceScale = 1.0f / (kLuminanceTolerance * noise + 0.01f * luminance + 0.003f * gMinLightWeight);
    const float2 distanceScale = 2.0f / max(radii * radii, 0.25f);

    const float angle = ManyLightsNoise(pixel, kManyLightsShadeSequence).y * TWO_PI;
    float4 diffuseSum = float4(diffuse.rgb, 1.0f);
    float4 specularSum = float4(specular.rgb, 1.0f);
    for (uint i = 0u; i < kTapCount; ++i)
    {
        // 面積あたりの数が同じになる、うずまき状の並び
        const float distance = radius * sqrt((float(i) + 0.5f) / float(kTapCount));
        const float theta = angle + 2.39996323f * float(i);
        const int2 neighbor = int2(round(float2(pixel) + float2(cos(theta), sin(theta)) * max(distance, 1.0f)));
        if (any(neighbor < 0) || any(neighbor >= int2(gWidth, gHeight)))
        {
            continue;
        }
        const float4 neighborDiffuse = gDiffuseHistory.Load(int3(neighbor, 0));
        if (neighborDiffuse.a <= 0.0f)
        {
            continue;
        }
        const float2 offset = float2(neighbor - int2(pixel));
        float3 neighborNormal;
        float neighborDepth;
        UnpackHistoryGuide(gHistoryGuide.Load(int3(neighbor, 0)), neighborNormal, neighborDepth);
        const float height = neighborDepth * (planeRay + dot(planeRayStep, offset)) - planePosition;
        const float alignment = saturate(dot(normal, neighborNormal));
        const float planeWeight = exp(-abs(height) * planeScale);
        const float4 neighborSpecular = gSpecularHistory.Load(int3(neighbor, 0));
        const float2 difference = abs(float2(Luminance(neighborDiffuse.rgb), Luminance(neighborSpecular.rgb)) - luminance);
        const float2 weight = planeWeight * float2(pow(alignment, 32.0f), pow(alignment, specularNormalPower))
            * exp(-difference * luminanceScale - dot(offset, offset) * distanceScale);
        diffuseSum += float4(neighborDiffuse.rgb, 1.0f) * weight.x;
        specularSum += float4(neighborSpecular.rgb, 1.0f) * weight.y;
    }
    gDiffuseOutput[pixel] = float4(max(diffuseSum.rgb / diffuseSum.a, 0.0f), 1.0f);
    gSpecularOutput[pixel] = float4(max(specularSum.rgb / specularSum.a, 0.0f), 1.0f);
}
