#ifndef RT_FORWARD_REFLECTION_HLSLI
#define RT_FORWARD_REFLECTION_HLSLI

// ============================================================
// 半透明の物に、まわりの物を鏡として映す（ピクセルシェーダの中でレイを 1 本撃つ）
// ps_6_6 と、CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED のルートシグネチャが要る
// ============================================================

#define RT_HIT_REGISTER_SPACE space7
#include "RTReflectionRay.hlsli"

// C++ 側 RTReflection.cpp の RTForwardReflectionConstants と一致させること
struct RTForwardReflectionConstants
{
    float3 backgroundColor; // 空が無いときに、当たらなかったレイが返す色（リニア）
    float intensity;        // レイの結果を使う割合
    float maxRayDistance;   // レイの長さ [m]
    float pixelAngle;       // 1 画素の視線の広がり（1m 先での幅 [m]）
    uint sceneIndex;        // TLAS（番号はヒープ内のインデックス。以下同じ）
    uint pointLightsIndex;
    uint spotLightsIndex;
    uint areaLightsIndex;
    uint pointLightCount;
    uint spotLightCount;
    uint areaLightCount;
    uint pointSpotShadowMask;
    uint areaShadowMask;
    uint pad;
};
ConstantBuffer<RTForwardReflectionConstants> gForwardReflection : register(b3, space7);

/// @brief 鏡として映す粗さ（左以下 = レイの結果だけ・右以上 = 空の映り込みだけ）
static const float2 kForwardMirrorRoughness = float2(0.1f, 0.25f);

/// @brief 面から鏡の向きへレイを 1 本撃つ
/// @param position ワールド座標
/// @param N        法線（正規化済み）
/// @param V        面からカメラへの向き（正規化済み）
/// @return rgb = 面に入ってくる光の明るさ / a = 空の映り込みを置き換える割合
float4 TraceForwardReflection(float3 position, float3 N, float3 V, float roughness)
{
    // 画面での微分は、分岐の前に求める
    float3 faceNormal = cross(ddx(position), ddy(position));
    const float weight = gForwardReflection.intensity
        * (1.0f - smoothstep(kForwardMirrorRoughness.x, kForwardMirrorRoughness.y, roughness));
    if (weight <= 0.0f)
    {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    const float length2 = dot(faceNormal, faceNormal);
    faceNormal = (length2 > 1.0e-20f) ? faceNormal * rsqrt(length2) : N;
    faceNormal = (dot(faceNormal, V) < 0.0f) ? -faceNormal : faceNormal;

    const float viewDistance = length(gCamera.worldPosition - position);
    RayDesc ray;
    ray.Origin = position + faceNormal * max(0.002f, viewDistance * 1.0e-4f);
    ray.Direction = LiftAboveFace(reflect(-V, N), faceNormal);
    ray.TMin = 0.0f;
    ray.TMax = gForwardReflection.maxRayDistance;

    RTLocalLightTables lights;
    lights.pointLightsIndex = gForwardReflection.pointLightsIndex;
    lights.spotLightsIndex = gForwardReflection.spotLightsIndex;
    lights.areaLightsIndex = gForwardReflection.areaLightsIndex;
    lights.pointLightCount = gForwardReflection.pointLightCount;
    lights.spotLightCount = gForwardReflection.spotLightCount;
    lights.areaLightCount = gForwardReflection.areaLightCount;
    lights.pointSpotShadowMask = gForwardReflection.pointSpotShadowMask;
    lights.areaShadowMask = gForwardReflection.areaShadowMask;

    RaytracingAccelerationStructure scene = ResourceDescriptorHeap[gForwardReflection.sceneIndex];
    const float alpha = roughness * roughness;
    const RTReflectionRayResult result = TraceReflectionRay(scene, lights, ray, roughness,
        viewDistance * gForwardReflection.pixelAngle, gForwardReflection.pixelAngle + 2.0f * alpha * kRayLobeShare,
        gForwardReflection.backgroundColor, false, 0u);
    return float4(result.radiance, weight);
}

#endif // RT_FORWARD_REFLECTION_HLSLI
