#ifndef LOCAL_LIGHT_SAMPLE_HLSLI
#define LOCAL_LIGHT_SAMPLE_HLSLI

// ============================================================
// 点光源・スポット・エリアのライトが、空間の 1 点に届ける光の向きと弱まり方
// （画面の合成・半透明の物・霧・レイの当たった点の照明が、同じ式を使う）
// ============================================================

#include "LightStructures.hlsli"

/// @brief 逆二乗に使う距離の下限 [m]
static const float kLocalLightMinDistance = 0.1f;

/// @brief 1 点に届くライトの光
struct LocalLightSample
{
    float3 direction;   // 点からライトへの向き
    float distance;     // ライトまでの距離 [m]
    float attenuation;  // LocalLight::color に掛ける弱まり方（逆二乗則 × 届く距離の端の窓 × ライトの形）
};

/// @brief エリアの発光面の上で、点にいちばん近い点を求める
/// @param outShape 発光面を面の向きへ伸ばした筒の外へ出た分の弱まり方
float3 ClosestPointOnAreaLight(LocalLight light, float3 position, out float outShape)
{
    const float3 up = cross(light.direction, light.right);
    const float3 offset = position + light.direction * dot(light.position - position, light.direction) - light.position;
    const float2 local = float2(dot(offset, light.right), dot(offset, up));
    const float2 clamped = clamp(local, -light.halfSize, light.halfSize);
    const float outside = length(max(abs(local) - light.halfSize, 0.0f));
    outShape = 1.0f;
    if (outside > 0.001f)
    {
        outShape = 1.0f - saturate(outside / max(max(light.halfSize.x, light.halfSize.y), 1.0e-4f));
        outShape = outShape * outShape * outShape;
    }
    return light.position + light.right * clamped.x + up * clamped.y;
}

/// @brief 点光源・スポット・エリアの光を求める（エリアは発光面のいちばん近い点から届くとみなす）
/// @param minDistance 逆二乗に使う距離の下限 [m]（kLocalLightMinDistance 以上）
/// @return 光が届くか
bool SampleLocalLight(LocalLight light, float3 position, float minDistance, out LocalLightSample result)
{
    result = (LocalLightSample)0;
    const uint type = LocalLightType(light);
    float shape = 1.0f;
    float3 target = light.position;
    if (type == kLightTypeArea)
    {
        target = ClosestPointOnAreaLight(light, position, shape);
    }

    const float3 toLight = target - position;
    const float distance = length(toLight);
    if (distance >= light.range)
    {
        return false;
    }
    const float3 direction = toLight / max(distance, 0.001f);
    if (type == kLightTypeSpot)
    {
        const float cosTheta = dot(-direction, light.direction);
        if (cosTheta < light.cosOuter)
        {
            return false;
        }
        shape = saturate((cosTheta - light.cosOuter) / max(light.cosInner - light.cosOuter, 1.0e-4f));
    }
    else if (type == kLightTypeArea)
    {
        shape *= max(dot(light.direction, -direction), 0.0f);
    }

    const float ratio = distance / light.range;
    const float window = saturate(1.0f - ratio * ratio * ratio * ratio);
    result.direction = direction;
    result.distance = distance;
    result.attenuation = window * window * shape / max(distance * distance, minDistance * minDistance);
    return true;
}

#endif // LOCAL_LIGHT_SAMPLE_HLSLI
