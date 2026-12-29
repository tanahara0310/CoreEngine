#ifndef RAIN_WALL_FLOW_HLSLI
#define RAIN_WALL_FLOW_HLSLI

// ============================================================
// 壁を伝って流れ落ちる水の筋を、ワールドの位置と時刻から求める関数
// ============================================================

#include "RainRandom.hlsli"

/// @brief 壁を流れる水
struct WallFlow
{
    float slope; // 壁に沿った横の向きへの傾き
    float film;  // 水の膜の濃さ [0,1]
};

/// @brief 筋の幅 [m]
static const float kWallStreakWidth = 0.012f;
/// @brief 筋の横の面の傾き
static const float kWallStreakSlope = 0.55f;
/// @brief 水の速さ [m/秒]（つるつるした面・ざらざらした面）
static const float2 kWallFlowSpeed = float2(0.55f, 0.07f);

/// @brief 壁を流れる水を求める
/// @param across 壁に沿った横の位置 [m]
/// @param height 高さ [m]
/// @param roughness 乾いた面の粗さ
/// @param amount 雨の強さ [0,1]
WallFlow ComputeWallFlow(float across, float height, float roughness, float time, float amount)
{
    static const uint kLayers = 2;
    static const float kColumnMeters[kLayers] = { 0.06f, 0.11f };
    const float speed = lerp(kWallFlowSpeed.x, kWallFlowSpeed.y, smoothstep(0.2f, 0.8f, roughness));
    WallFlow flow = (WallFlow)0;
    [unroll]
    for (uint layer = 0; layer < kLayers; ++layer)
    {
        const float position = across / kColumnMeters[layer];
        const int column = (int)floor(position);
        const float4 random = RainRandom(uint4((uint)column, layer, 0u, 7u));
        // 弱い雨では、筋を減らす
        if (random.x >= amount * 0.8f)
        {
            continue;
        }
        // 筋は左右へゆるく曲がりながら下りる
        const float bend = sin(height * lerp(3.0f, 7.0f, random.y) + random.z * 40.0f) * 0.6f
            + sin(height * lerp(11.0f, 17.0f, random.z) + random.y * 40.0f) * 0.4f;
        const float center = 0.5f + bend * 0.22f;
        const float side = (position - (float)column - center) * kColumnMeters[layer] / kWallStreakWidth;
        // 先頭が太く、尾へ向かって細く消える
        const float length = lerp(0.7f, 1.8f, random.w);
        const float tail = frac((height + time * speed * lerp(0.7f, 1.3f, random.y)) / length + random.z);
        const float body = smoothstep(0.0f, 0.012f / length, tail) * (1.0f - tail) * (1.0f - tail);
        const float width = lerp(0.35f, 1.0f, 1.0f - tail);
        const float film = saturate(1.0f - abs(side) / width) * body;
        flow.slope += clamp(side / width, -1.0f, 1.0f) * film * kWallStreakSlope * 2.0f;
        flow.film = max(flow.film, saturate(film * 2.0f));
    }
    return flow;
}

#endif // RAIN_WALL_FLOW_HLSLI
