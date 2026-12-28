// ============================================================
// 雨粒：落ちる向きへ伸びた細い筋
// ============================================================

#include "RainDrop.hlsli"
#include "../Include/Rain/RainDropCommon.hlsli"

/// @brief 雨粒を置く範囲（横の幅と高さ）[m]
static const float kFieldSize = 24.0f;
static const float kFieldHeight = 14.0f;
/// @brief 範囲の真ん中を、カメラの前へずらす距離 [m]
static const float kFieldForward = 7.0f;
/// @brief 落ちる速さ [m/秒]
static const float2 kFallSpeed = float2(6.5f, 9.0f);
/// @brief 筋の長さにあたる時間 [秒] と、筋の幅 [m]
static const float kStreakSeconds = 0.035f;
static const float kStreakWidth = 0.0035f;
/// @brief 筋のいちばん濃い所
static const float kOpacity = 0.55f;
/// @brief カメラのすぐ前で消す距離と、範囲の端で消す距離 [m]
static const float2 kNearFade = float2(0.4f, 1.2f);
static const float2 kFarFade = float2(13.0f, 17.0f);

RainDropVertex main(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    RainDropVertex output = (RainDropVertex)0;
    output.position = kCulledPosition;

    const float4 random = RainRandom(uint4(instanceId, 0u, 0u, 21u));
    const float speed = lerp(kFallSpeed.x, kFallSpeed.y, random.x);
    // 高さは時間とともに下がり、下へ抜けたら次の粒として上から落ちる
    const float fallen = random.y * kFieldHeight - speed * gTime;
    const float drop = floor((gCameraPosition.y + 2.0f - fallen) / kFieldHeight + 0.5f);
    const float height = fallen + drop * kFieldHeight;

    // 横の位置は、雨の筋（落ちても変わらない）で決める
    const float4 place = RainRandom(uint4(instanceId, asuint((int)drop), 0u, 22u));
    const float2 forward = gCameraForward.xz / max(length(gCameraForward.xz), 1.0e-3f);
    const float2 fieldCenter = gCameraPosition.xz + forward * kFieldForward - gRainMapView.slope * gCameraPosition.y;
    const float2 column = WrapAround(place.xy * kFieldSize, fieldCenter, kFieldSize);
    if (LoadRainSurfaceHeight(column) > height)
    {
        return output;
    }
    const float3 center = float3(column.x + gRainMapView.slope.x * height, height, column.y + gRainMapView.slope.y * height);

    const float3 toCamera = gCameraPosition - center;
    const float dist = length(toCamera);
    const float fade = smoothstep(kNearFade.x, kNearFade.y, dist) * (1.0f - smoothstep(kFarFade.x, kFarFade.y, dist));
    if (fade <= 0.0f)
    {
        return output;
    }
    // 1 画素より細い筋は、1 画素の幅で描いて、その分だけ薄くする
    const float width = max(kStreakWidth, gPixelAngle * dist);
    const float opacity = kOpacity * fade * min(kStreakWidth / width * 1.6f, 1.0f) * lerp(0.6f, 1.0f, random.z);
    const float3 side = normalize(cross(gRainDirection, toCamera / dist));
    const float2 corner = QuadCorner(vertexId);
    const float3 position = center + side * ((corner.x - 0.5f) * width)
        - gRainDirection * ((corner.y - 0.5f) * speed * kStreakSeconds);
    output.position = mul(float4(position, 1.0f), gViewProjection);
    output.uv = corner;
    output.color = float4(LightRain(center), opacity);
    return output;
}
