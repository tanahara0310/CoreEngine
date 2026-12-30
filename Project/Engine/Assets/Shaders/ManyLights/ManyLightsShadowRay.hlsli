#ifndef MANY_LIGHTS_SHADOW_RAY_HLSLI
#define MANY_LIGHTS_SHADOW_RAY_HLSLI

// ============================================================
// 大量のライトの照明：画素に写っている面から、ライトへ撃つ影のレイ
// 【include する側の決まり】ManyLightsCommon.hlsli と LightStructures.hlsli を先に取り込むこと
// ============================================================

#include "../Include/RayTracing/RTTrace.hlsli"

/// @brief D24_UNORM の深度の 1 コード
static const float kDepthQuantum = 1.0f / 16777216.0f;
/// @brief 法線と面の向きの一致（余弦）がこの幅の下の端より小さい面（草の葉など）は、法線の向きへ始点をずらす
static const float2 kFaceAgreement = float2(0.5f, 0.8f);

/// @brief 影のレイを撃つ面
struct ShadowReceiver
{
    float3 position;
    float3 offsetNormal;  // 始点をずらす向き
    float depthError;     // 深度の 1 コードぶんのずれ [m]
    float pixelFootprint; // 1 画素が覆う幅 [m]
};

ShadowReceiver LoadShadowReceiver(Texture2D<float> depthTexture, uint2 pixel, float3 normal)
{
    ShadowReceiver receiver;
    const float ndcDepth = depthTexture.Load(int3(pixel, 0));
    const float2 ndc = ManyLightsPixelToNDC(pixel);
    receiver.position = ReconstructWorldPosition(ndc, ndcDepth, gInvViewProj);
    receiver.depthError = length(receiver.position
        - ReconstructWorldPosition(ndc, max(ndcDepth - kDepthQuantum, 0.0f), gInvViewProj));
    receiver.pixelFootprint = length(
        ReconstructWorldPosition(ndc + float2(2.0f / float(gWidth), 0.0f), ndcDepth, gInvViewProj) - receiver.position);

    const float tolerance = 0.002f + 2.0f * receiver.depthError / max(receiver.pixelFootprint, 1.0e-6f);
    const float3 faceNormal = ReconstructFaceNormal(depthTexture, int2(pixel), ndcDepth, receiver.position, normal,
        normalize(gViewPosition - receiver.position), tolerance, float2(gWidth, gHeight), gInvViewProj);
    receiver.offsetNormal = normalize(
        lerp(normal, faceNormal, smoothstep(kFaceAgreement.x, kFaceAgreement.y, dot(normal, faceNormal))));
    return receiver;
}

/// @brief axis に垂直な半径 radius の円板の上に一様に散らした点の、中心からのずれ
float3 SampleLightDisk(float3 axis, float radius, float2 random)
{
    float3 tangent;
    float3 bitangent;
    BuildOrthonormalBasis(axis, tangent, bitangent);
    const float r = radius * sqrt(random.x);
    const float phi = random.y * TWO_PI;
    return (tangent * cos(phi) + bitangent * sin(phi)) * r;
}

/// @brief ライトの光る球か発光面の上の 1 点から、光が面へ届くか
/// @param random 光る面の上の点を選ぶ [0,1) の乱数 2 つ
bool IsLightVisible(RaytracingAccelerationStructure scene, RTSceneTables tables, ShadowReceiver receiver,
    LocalLight light, float2 random)
{
    const float3 toCenter = normalize(light.position - receiver.position);
    float3 target = light.position;
    if (LocalLightType(light) == kLightTypeArea)
    {
        const float3 up = cross(light.direction, light.right);
        target += light.right * ((random.x * 2.0f - 1.0f) * light.halfSize.x)
            + up * ((random.y * 2.0f - 1.0f) * light.halfSize.y);
    }
    else if (light.sourceRadius > 0.0f)
    {
        target += SampleLightDisk(toCenter, light.sourceRadius, random);
    }

    // かすめる向きほど、始点を面から離す
    const float slope = clamp(1.0f / max(dot(receiver.offsetNormal, toCenter), 0.15f), 1.0f, 6.0f);
    const float bias = max(gShadowBias, receiver.depthError * 4.0f) * slope;

    RayDesc ray;
    ray.Origin = receiver.position + receiver.offsetNormal * bias + toCenter * bias * 0.5f;
    const float3 toTarget = target - ray.Origin;
    const float targetDistance = length(toTarget);
    ray.Direction = toTarget / max(targetDistance, 1.0e-4f);
    ray.TMin = 0.001f;
    ray.TMax = max(min(targetDistance - 0.01f, gMaxRayDistance), ray.TMin);
    return !TraceRTOcclusion(scene, tables, ray, kRTInstanceMaskShadowCaster, receiver.pixelFootprint, 0.0f);
}

#endif // MANY_LIGHTS_SHADOW_RAY_HLSLI
