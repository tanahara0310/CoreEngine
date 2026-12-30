#ifndef LOCAL_LIGHT_SAMPLE_HLSLI
#define LOCAL_LIGHT_SAMPLE_HLSLI

// ============================================================
// 点光源・スポット・エリアのライトが、空間の 1 点に届ける光の向きと弱まり方
// （画面の合成・半透明の物・霧・レイの当たった点の照明が、同じ式を使う）
// エリアは発光面の形で積分する。光る管は、点の方を向いた細い発光面とみなして、エリアと同じ式で扱う。
// ============================================================

#include "LightStructures.hlsli"
#include "LightProfile.hlsli"

/// @brief 逆二乗に使う距離の下限 [m]
static const float kLocalLightMinDistance = 0.1f;
/// @brief 光る管の半径の下限 [m]
static const float kTubeLightMinRadius = 0.005f;

/// @brief 1 点に届くライトの光
struct LocalLightSample
{
    float3 direction;   // 点からライトへの向き（発光面なら、届く光を平均した向き）
    float distance;     // その向きでライトに着くまでの距離 [m]
    float attenuation;  // LocalLight::color に掛ける弱まり方（逆二乗則 × falloff）
    float falloff;      // 届く距離の端の窓 × スポットの円すい × 配光
    float quadShare;    // 発光面の見かけの大きさ（余弦で重み付け。半球いっぱいで 1）。発光面でなければ 0
};

/// @brief 点から見た四角い発光面（角の並びは、点から見て、和の向きが発光面へ向く順）
struct LightQuad
{
    float3 corner[4]; // 点からの相対位置。0 = 左下、1 = 左上、2 = 右上、3 = 右下（右 = LocalLight::right）
};

LightQuad MakeLightQuad(LocalLight light, float3 position)
{
    const float3 center = light.position - position;
    const float3 right = light.right * light.halfSize.x;
    const float3 up = cross(light.direction, light.right) * light.halfSize.y;
    LightQuad quad;
    quad.corner[0] = center - right - up;
    quad.corner[1] = center - right + up;
    quad.corner[2] = center + right + up;
    quad.corner[3] = center + right - up;
    return quad;
}

/// @brief 四角形の辺 1 本ぶんの積分（a と b は正規化済み。角度 / sin(角度) は多項式で近似する）
float3 IntegrateQuadEdge(float3 a, float3 b)
{
    const float x = dot(a, b);
    const float y = abs(x);
    const float near = 1.5707849f + y * (-0.99934624f + y * (0.77616828f + y * (-0.61081725f
        + y * (0.40933167f + y * (-0.18571711f + y * 0.039597773f)))));
    return cross(a, b) * (x > 0.0f ? near : PI * rsqrt(max(1.0f - x * x, 1.0e-7f)) - near);
}

/// @brief 四角形から届く光を余弦で重み付けして足した向き（長さ = 見かけの大きさ。地平線で切る前）
float3 IntegrateQuad(LightQuad quad)
{
    const float3 a = normalize(quad.corner[0]);
    const float3 b = normalize(quad.corner[1]);
    const float3 c = normalize(quad.corner[2]);
    const float3 d = normalize(quad.corner[3]);
    return (IntegrateQuadEdge(a, b) + IntegrateQuadEdge(b, c) + IntegrateQuadEdge(c, d) + IntegrateQuadEdge(d, a)) / TWO_PI;
}

/// @brief 光る管を、点の方を向いた細い発光面に置き換える
LocalLight FaceTubeLight(LocalLight light, float3 position)
{
    const float3 toPoint = position - light.position;
    const float3 side = toPoint - light.right * dot(toPoint, light.right);
    light.direction = side * rsqrt(max(dot(side, side), 1.0e-12f));
    light.halfSize.y = max(light.sourceRadius, kTubeLightMinRadius);
    return light;
}

/// @brief 発光面の上で、点にいちばん近い点までの距離
float DistanceToQuad(LocalLight light, float3 position)
{
    const float3 offset = position - light.position;
    const float3 local = float3(
        dot(offset, light.right), dot(offset, cross(light.direction, light.right)), dot(offset, light.direction));
    return length(float3(max(abs(local.xy) - light.halfSize, 0.0f), local.z));
}

/// @brief 点光源・スポット・エリアの光を求める
/// @param profiles    配光の表
/// @param minDistance 逆二乗に使う距離の下限 [m]（kLocalLightMinDistance 以上）
/// @return 光が届くか
bool SampleLocalLight(LocalLight light, StructuredBuffer<uint> profiles, float3 position, float minDistance,
    out LocalLightSample result)
{
    result = (LocalLightSample)0;
    const float3 toCenter = light.position - position;
    const float centerDistance = length(toCenter);
    const float3 centerDirection = toCenter / max(centerDistance, 0.001f);
    const float3 axis = light.direction;
    const bool isTube = IsTubeLight(light);
    const bool isQuad = isTube || LocalLightType(light) == kLightTypeArea;
    if (isTube)
    {
        light = FaceTubeLight(light, position);
    }

    const float edgeDistance = isQuad ? DistanceToQuad(light, position) : centerDistance;
    if (edgeDistance >= light.range)
    {
        return false;
    }
    const float ratio = edgeDistance / light.range;
    const float window = saturate(1.0f - ratio * ratio * ratio * ratio);
    result.falloff = window * window;
    if (LocalLightType(light) == kLightTypeSpot)
    {
        const float cosTheta = dot(-centerDirection, axis);
        if (cosTheta < light.cosOuter)
        {
            return false;
        }
        result.falloff *= saturate((cosTheta - light.cosOuter) / max(light.cosInner - light.cosOuter, 1.0e-4f));
    }
    if ((light.flags & kLocalLightHasProfile) != 0u)
    {
        result.falloff *= SampleLightProfile(profiles, light.emissionIndex, -centerDirection, axis, light.right);
    }

    if (isQuad)
    {
        const float height = -dot(toCenter, light.direction);
        if (height <= 0.0f)
        {
            return false;
        }
        const float3 sum = IntegrateQuad(MakeLightQuad(light, position));
        result.quadShare = length(sum);
        if (result.quadShare <= 1.0e-9f)
        {
            return false;
        }
        result.direction = sum / result.quadShare;
        result.distance = height / max(-dot(result.direction, light.direction), 1.0e-4f);
        const float area = 4.0f * light.halfSize.x * light.halfSize.y;
        result.attenuation = result.falloff * min(PI * result.quadShare / max(area, 1.0e-6f), 1.0f / (minDistance * minDistance));
        return true;
    }
    result.direction = centerDirection;
    result.distance = centerDistance;
    const float nearest = max(minDistance, light.sourceRadius);
    result.attenuation = result.falloff / max(centerDistance * centerDistance, nearest * nearest);
    return true;
}

#endif // LOCAL_LIGHT_SAMPLE_HLSLI
