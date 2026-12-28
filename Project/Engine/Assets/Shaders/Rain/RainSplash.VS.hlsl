// ============================================================
// 水はね：雨粒が当たった所で、小さな水の粒が跳ねる
// ============================================================

#include "RainDrop.hlsli"
#include "../Include/Rain/RainDropCommon.hlsli"

/// @brief 水はねを置く範囲の幅 [m] と、範囲の真ん中をカメラの前へずらす距離 [m]
static const float kFieldSize = 18.0f;
static const float kFieldForward = 6.0f;
/// @brief 跳ねてから消えるまでの時間 [秒]
static const float2 kLifeSeconds = float2(0.14f, 0.26f);
/// @brief 四角形の幅 [m]（高さも同じ）
static const float2 kSize = float2(0.05f, 0.10f);
static const float kOpacity = 0.65f;
/// @brief 遠くで消す距離 [m]
static const float2 kFarFade = float2(9.0f, 14.0f);

RainDropVertex main(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    RainDropVertex output = (RainDropVertex)0;
    output.position = kCulledPosition;

    // 消えるたびに、別の所へ落ちる
    const float4 random = RainRandom(uint4(instanceId, 0u, 0u, 31u));
    const float cycle = gTime / lerp(kLifeSeconds.x, kLifeSeconds.y, random.x) + random.y;
    const float4 place = RainRandom(uint4(instanceId, (uint)floor(cycle), 0u, 32u));
    const float2 forward = gCameraForward.xz / max(length(gCameraForward.xz), 1.0e-3f);
    const float2 fieldCenter = gCameraPosition.xz + forward * kFieldForward - gRainMapView.slope * gCameraPosition.y;
    const float2 column = WrapAround(place.xy * kFieldSize, fieldCenter, kFieldSize);

    float height = LoadRainSurfaceHeight(column);
    const float2 waterPosition = column + gRainMapView.slope * gWaterHeight;
    if (gWaterEnabled != 0 && all(abs(waterPosition - gWaterRegion.xy) <= gWaterRegion.zw))
    {
        height = max(height, gWaterHeight);
    }
    if (height <= kRainMapNoSurface * 0.5f)
    {
        return output;
    }
    const float3 base = float3(column.x + gRainMapView.slope.x * height, height, column.y + gRainMapView.slope.y * height);
    const float dist = length(gCameraPosition - base);
    const float fade = 1.0f - smoothstep(kFarFade.x, kFarFade.y, dist);
    if (fade <= 0.0f)
    {
        return output;
    }
    const float size = lerp(kSize.x, kSize.y, place.z);
    const float2 corner = QuadCorner(vertexId);
    const float3 right = normalize(float3(gCameraRight.x, 0.0f, gCameraRight.z));
    const float3 position = base + right * ((corner.x - 0.5f) * size) + float3(0.0f, corner.y * size, 0.0f);
    output.position = mul(float4(position, 1.0f), gViewProjection);
    output.uv = corner;
    output.color = float4(LightRain(base), kOpacity * fade);
    output.variation = float2(place.w, frac(cycle));
    return output;
}
