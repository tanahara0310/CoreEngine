// LensFlareMeasure.CS.hlsl - 見えている太陽の明るさを測る
// 太陽の円のまわりを 64x64 点で調べ、閾値を超えた明るさの合計を太陽の円の面積で割る。
// 結果（rgb）は手前の物や雲で隠れた分だけ下がる。前のフレームの値と混ぜて 1x1 へ書く。

#include "LensFlareCommon.hlsli"

Texture2D<float4> gSceneColor : register(t0);
RWTexture2D<float4> gSunMeasure : register(u0);
SamplerState gLinearClamp : register(s0);

static const uint kThreadCount = 256;
static const uint kGrid = 64;
static const float kMeasureScale = 1.25f;

groupshared float3 gSum[kThreadCount];

[numthreads(kThreadCount, 1, 1)]
void main(uint3 groupThreadId : SV_GroupThreadID)
{
    const uint tid = groupThreadId.x;
    const float screenH = float(gScreenSize.y);

    // 画素の単位の太陽の円
    const float2 centerPx = gSunUv * float2(gScreenSize);
    const float sunRadiusPx = max(gSunRadius * screenH, 0.75f);
    const float measureRadiusPx = sunRadiusPx * kMeasureScale + 1.0f;
    const float stepPx = 2.0f * measureRadiusPx / float(kGrid);

    float3 sum = 0.0f;
    [loop]
    for (uint i = tid; i < kGrid * kGrid; i += kThreadCount)
    {
        const float2 cell = float2(i % kGrid, i / kGrid) + 0.5f;
        const float2 offsetPx = (cell - 0.5f * float(kGrid)) * stepPx;
        const float dist = length(offsetPx);
        const float2 uv = (centerPx + offsetPx) / float2(gScreenSize);
        if (dist > measureRadiusPx || any(uv < 0.0f) || any(uv > 1.0f))
        {
            continue;
        }
        float3 color = gSceneColor.SampleLevel(gLinearClamp, uv, 0).rgb;
        color *= LensFlareThresholdWeight(Luminance(color));
        const float edge = 1.0f - smoothstep(measureRadiusPx - stepPx * 2.0f, measureRadiusPx, dist);
        sum += color * edge;
    }

    gSum[tid] = sum;
    GroupMemoryBarrierWithGroupSync();

    [unroll]
    for (uint stride = kThreadCount / 2; stride > 0; stride >>= 1)
    {
        if (tid < stride)
        {
            gSum[tid] += gSum[tid + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (tid == 0)
    {
        // 測った面積の合計を太陽の円の面積で割り、円の中の平均の明るさにする
        const float sampleArea = stepPx * stepPx;
        float3 measured = gSum[0] * sampleArea / (PI * sunRadiusPx * sunRadiusPx);
        measured = (gSunValid > 0.5f) ? min(measured, 60000.0f) : 0.0f;

        const float3 previous = gSunMeasure[uint2(0, 0)].rgb;
        const bool usable = gHistoryReset < 0.5f && all(previous >= 0.0f) && all(previous < 1e6f);
        gSunMeasure[uint2(0, 0)] = float4(usable ? lerp(previous, measured, 0.5f) : measured, 1.0f);
    }
}
