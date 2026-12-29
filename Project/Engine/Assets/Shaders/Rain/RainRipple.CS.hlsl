// ============================================================
// 雨の波紋：水面に落ちた雨粒の輪が広がる様子を、水面の傾きとして 1 枚の画像に作る
// 大きさの違う升目を 4 枚重ね、升ごとに 1 粒ずつ、時間をずらして落とす。端はつながる。
// ============================================================

#include "../Include/Rain/RainRandom.hlsli"
#include "../Include/Rain/RainRippleCommon.hlsli"

// CPU 側 Graphics/Rain/RainGpuTypes.h の RippleConstants と一致させること
cbuffer RainRippleConstants : register(b0)
{
    float gTime;   // 時刻 [秒]
    float gAmount; // 雨の強さ [0,1]
    float2 gPad0_;
};

RWTexture2D<float2> gRippleSlopes : register(u0); // 水面の傾き（x と z の向き）

static const uint kLayerCount = 4;
/// @brief 升目の 1 辺の数（層ごと）
static const uint kCellCounts[kLayerCount] = { 6, 5, 4, 7 };
/// @brief 輪の波の幅と、波 1 つの長さ [m]
static const float kRingWidth = 0.016f;
static const float kWaveLength = 0.026f;
/// @brief いちばん急な所の傾き
static const float kMaxSlope = 0.45f;

/// @brief 升 1 つに落ちた雨粒が作る傾き
/// @param position 升目の座標（升 1 つが 1）
float2 DropSlope(float2 position, int2 cell, uint layer, uint cellCount)
{
    const uint2 wrapped = (uint2)(cell + (int)cellCount) % cellCount;
    const float4 timing = RainRandom(uint4(wrapped, layer, 0xffffu));
    const float cycle = gTime / lerp(0.7f, 1.2f, timing.x) + timing.y;
    const float4 drop = RainRandom(uint4(wrapped, layer, (uint)floor(cycle)));
    // 弱い雨では、落ちる粒を減らす
    if (drop.z >= saturate(gAmount * (float)kLayerCount - (float)layer))
    {
        return float2(0.0f, 0.0f);
    }
    const float cellMeters = kRainRippleTileMeters / (float)cellCount;
    const float2 offset = (position - (float2)cell - drop.xy) * cellMeters;
    const float dist = length(offset);
    const float age = frac(cycle);
    const float ringRadius = age * (0.5f * cellMeters - kRingWidth);
    const float fromRing = (dist - ringRadius) / kRingWidth;
    const float strength = (1.0f - age) * (1.0f - age) * smoothstep(0.0f, 0.06f, age);
    const float wave = sin(6.2831853f * (dist - ringRadius) / kWaveLength) * exp(-fromRing * fromRing);
    return offset / max(dist, 1.0e-4f) * (wave * strength * kMaxSlope);
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const float2 uv = ((float2)dispatchThreadId.xy + 0.5f) / (float)kRainRippleResolution;
    float2 slope = float2(0.0f, 0.0f);
    for (uint layer = 0; layer < kLayerCount; ++layer)
    {
        const uint cellCount = kCellCounts[layer];
        const float2 position = uv * (float)cellCount;
        // 輪の半径は升の半分までなので、近い 2x2 の升だけを調べる
        const int2 base = (int2)floor(position - 0.5f);
        for (uint i = 0; i < 4; ++i)
        {
            slope += DropSlope(position, base + int2(i & 1u, i >> 1u), layer, cellCount);
        }
    }
    gRippleSlopes[dispatchThreadId.xy] = slope;
}
