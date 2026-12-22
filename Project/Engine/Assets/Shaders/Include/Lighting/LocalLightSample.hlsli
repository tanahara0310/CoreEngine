#ifndef LOCAL_LIGHT_SAMPLE_HLSLI
#define LOCAL_LIGHT_SAMPLE_HLSLI

// ============================================================
// 点光源・スポット・エリアライトが、面の 1 点に届ける光の向きと弱まり方
// （DeferredLighting.PS.hlsl と、レイの当たった点の照明が使う）
// ============================================================

#include "LightStructures.hlsli"

/// @brief 面の 1 点に届くライトの光
struct LocalLightSample
{
    float3 direction;   // 面からライトへの向き
    float distance;     // ライトまでの距離 [m]
    float attenuation;  // 強さに掛ける弱まり方（逆二乗則 × 届く距離の端の窓 × ライトの形）
};

/// @brief 点光源の光を求める
/// @return 光が届くか
bool SamplePointLight(PointLightData light, float3 position, out LocalLightSample result)
{
    result = (LocalLightSample)0;
    float3 tv = light.position - position;
    float d = length(tv);
    if (!light.enabled || d >= light.radius)
    {
        return false;
    }
    // 物理ベース: 純粋な逆二乗則（intensity は光度 [cd] 由来。最小距離 10cm でクランプ）
    float attenuation = 1.0f / max(d * d, 0.01f);
    float distRatio = d / light.radius;
    float rangeFactor = saturate(1.0f - distRatio * distRatio * distRatio * distRatio);
    attenuation *= rangeFactor * rangeFactor;
    result.direction = normalize(tv);
    result.distance = d;
    result.attenuation = attenuation;
    return true;
}

/// @brief スポットライトの光を求める
/// @return 光が届くか
bool SampleSpotLight(SpotLightData light, float3 position, out LocalLightSample result)
{
    result = (LocalLightSample)0;
    float3 tv = light.position - position;
    float d = length(tv);
    if (!light.enabled || d >= light.distance)
    {
        return false;
    }
    float3 L = normalize(tv);
    // 物理ベース: 純粋な逆二乗則（ポイントライトと同一式）
    float attenuation = 1.0f / max(d * d, 0.01f);
    float distRatio = d / light.distance;
    float rangeFactor = saturate(1.0f - distRatio * distRatio * distRatio * distRatio);
    attenuation *= rangeFactor * rangeFactor;
    float cosTheta = dot(-L, normalize(light.direction));
    if (cosTheta < light.cosAngle)
    {
        return false;
    }
    float spotFactor = saturate((cosTheta - light.cosAngle) / (light.cosFalloffStart - light.cosAngle));
    attenuation *= spotFactor;
    result.direction = L;
    result.distance = d;
    result.attenuation = attenuation;
    return true;
}

/// @brief エリアライトの光を求める（発光面のいちばん近い点から届くとみなす）
/// @return 光が届くか
bool SampleAreaLight(AreaLightData light, float3 position, out LocalLightSample result)
{
    result = (LocalLightSample)0;
    float3 toLight = light.position - position;
    float distToPlane = dot(toLight, light.normal);
    float3 projectedPoint = position + light.normal * distToPlane;
    float3 offset = projectedPoint - light.position;
    float u = dot(offset, light.right);
    float v = dot(offset, light.up);
    float halfW = light.width * 0.5f;
    float halfH = light.height * 0.5f;
    float clampedU = clamp(u, -halfW, halfW);
    float clampedV = clamp(v, -halfH, halfH);
    float3 closestPoint = light.position + light.right * clampedU + light.up * clampedV;

    float3 toClosest = closestPoint - position;
    float dist = length(toClosest);
    if (!light.enabled || dist >= light.range)
    {
        return false;
    }
    float3 L = toClosest / max(dist, 0.001f);

    // 物理ベース: 純粋な逆二乗則 + 範囲窓関数（intensity は 輝度[nt]×面積 由来）
    float distRatio = dist / light.range;
    float rangeFactor = saturate(1.0f - distRatio * distRatio * distRatio * distRatio);
    float distAttenuation = rangeFactor * rangeFactor / max(dist * dist, 0.01f);

    float shapeFactor = 1.0f;
    float outsideU = max(0.0f, abs(u) - halfW);
    float outsideV = max(0.0f, abs(v) - halfH);
    float outsideDist = sqrt(outsideU * outsideU + outsideV * outsideV);
    if (outsideDist > 0.001f)
    {
        float falloffRange = max(halfW, halfH);
        shapeFactor = 1.0f - saturate(outsideDist / falloffRange);
        shapeFactor = shapeFactor * shapeFactor * shapeFactor;
    }

    float facingFactor = max(0.0f, dot(light.normal, -L));
    result.direction = L;
    result.distance = dist;
    result.attenuation = distAttenuation * shapeFactor * facingFactor;
    return true;
}

#endif // LOCAL_LIGHT_SAMPLE_HLSLI
