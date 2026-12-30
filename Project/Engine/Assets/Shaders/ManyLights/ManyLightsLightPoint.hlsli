#ifndef MANY_LIGHTS_LIGHT_POINT_HLSLI
#define MANY_LIGHTS_LIGHT_POINT_HLSLI

// ============================================================
// 大量のライトの照明：影のレイが狙う、ライトの光る面の上の点
// ============================================================

#include "../Include/Common/Sampling.hlsli"
#include "../Include/Lighting/LocalLightSample.hlsli"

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

/// @brief ライトの光る球・管・発光面の上の 1 点（管は、点の方を向いた細い発光面とみなす）
/// @param random 点を選ぶ [0,1) の乱数 2 つ
float3 SampleLightPoint(LocalLight light, float3 position, float2 random)
{
    if (IsTubeLight(light))
    {
        light = FaceTubeLight(light, position);
    }
    else if (LocalLightType(light) != kLightTypeArea)
    {
        return light.position + SampleLightDisk(normalize(light.position - position), light.sourceRadius, random);
    }
    return light.position + light.right * ((random.x * 2.0f - 1.0f) * light.halfSize.x)
        + cross(light.direction, light.right) * ((random.y * 2.0f - 1.0f) * light.halfSize.y);
}

#endif // MANY_LIGHTS_LIGHT_POINT_HLSLI
