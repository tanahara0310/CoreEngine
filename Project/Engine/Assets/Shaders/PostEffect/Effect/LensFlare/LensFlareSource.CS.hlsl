// LensFlareSource.CS.hlsl - にじみの源（1/2 解像度）
// 太陽の近くで閾値を超えた明るさだけを、4x4 の平均で 1/2 解像度へ写す。

#include "LensFlareCommon.hlsli"

Texture2D<float4> gSceneColor : register(t0);
RWTexture2D<float4> gSource : register(u0);
SamplerState gLinearClamp : register(s0);

static const uint kGroupSize = 8;

[numthreads(kGroupSize, kGroupSize, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    if (dispatchId.x >= gSourceSize.x || dispatchId.y >= gSourceSize.y)
    {
        return;
    }

    const float2 uv = (float2(dispatchId.xy) + 0.5f) / float2(gSourceSize);
    const float2 fullTexel = 1.0f / float2(gScreenSize);

    // 双線形の 4 タップで 4x4 画素の平均を取る
    float3 color = 0.0f;
    color += gSceneColor.SampleLevel(gLinearClamp, uv + float2(-1.0f, -1.0f) * fullTexel, 0).rgb;
    color += gSceneColor.SampleLevel(gLinearClamp, uv + float2( 1.0f, -1.0f) * fullTexel, 0).rgb;
    color += gSceneColor.SampleLevel(gLinearClamp, uv + float2(-1.0f,  1.0f) * fullTexel, 0).rgb;
    color += gSceneColor.SampleLevel(gLinearClamp, uv + float2( 1.0f,  1.0f) * fullTexel, 0).rgb;
    color *= 0.25f;

    color *= LensFlareThresholdWeight(Luminance(color));

    // 太陽のまわりだけを残す
    const float pixel = 1.0f / float(gScreenSize.y);
    const float radius = max(gSunRadius * gSourceRadius, 4.0f * pixel);
    const float dist = length(LensFlareToAspect(uv - gSunUv));
    color *= (gSunValid > 0.5f) ? 1.0f - smoothstep(radius * 0.8f, radius, dist) : 0.0f;

    gSource[dispatchId.xy] = float4(min(color, 60000.0f), 1.0f);
}
