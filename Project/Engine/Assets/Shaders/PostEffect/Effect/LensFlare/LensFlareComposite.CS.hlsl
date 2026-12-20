// LensFlareComposite.CS.hlsl - レンズフレアの合成
// にじみ（1/2 解像度）とゴースト（1/2 解像度）と、絞り羽根の縁の回折による光芒を HDR の画面へ足す。

#include "LensFlareCommon.hlsli"

Texture2D<float4> gTexture : register(t0);    // フル解像度の HDR 入力
Texture2D<float4> gGlare : register(t1);      // にじみ（1/2 解像度）
Texture2D<float4> gGhosts : register(t2);     // ゴースト（1/2 解像度）
Texture2D<float4> gSunMeasure : register(t3); // 見えている太陽の明るさ（1x1）
RWTexture2D<float4> gOutput : register(u0);
SamplerState gLinearClamp : register(s0);

static const uint kGroupSize = 8;

// 光芒を描く波長 [mm]（R・G・B）
static const float3 kStarburstWavelength = float3(0.610e-3f, 0.545e-3f, 0.465e-3f);

// 羽根の縁ごとに、縁と直角の向きへ距離の 2 乗で弱まる筋を足す（v は太陽からの位置 [mm]）
float Starburst(float2 v, float pixelMm)
{
    const uint blades = (uint)max(gApertureBlades, 3.0f);
    const float seg = TWO_PI / float(blades);
    float sinSeg, cosSeg, sinDir, cosDir;
    sincos(seg, sinSeg, cosSeg);
    sincos(gApertureRotation + 0.5f * seg, sinDir, cosDir);
    float2 dir = float2(cosDir, sinDir);

    float total = 0.0f;
    for (uint e = 0; e < blades; ++e)
    {
        const float along = max(abs(dot(v, dir)), pixelMm);
        const float across = dot(v, float2(-dir.y, dir.x));
        const float fan = along * gStarburstFan;
        const float sigma2 = gStarburstWidth * gStarburstWidth + fan * fan;
        total += exp(-0.5f * across * across / sigma2) * rsqrt(sigma2) / (along * along);
        dir = float2(dir.x * cosSeg - dir.y * sinSeg, dir.x * sinSeg + dir.y * cosSeg);
    }
    const float r = length(v) / max(gStarburstCore, 1e-6f);
    return total * (1.0f - exp(-r * r)) * (1.0f / sqrt(TWO_PI));
}

[numthreads(kGroupSize, kGroupSize, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    if (dispatchId.x >= gScreenSize.x || dispatchId.y >= gScreenSize.y)
    {
        return;
    }

    const float4 scene = gTexture.Load(int3(dispatchId.xy, 0));
    const float2 uv = (float2(dispatchId.xy) + 0.5f) / float2(gScreenSize);

    float3 flare = gGlare.SampleLevel(gLinearClamp, uv, 0).rgb * (gGlareIntensity * gGlareNorm);

    const float3 sunLight = gSunMeasure.Load(int3(0, 0, 0)).rgb;
    if (Luminance(sunLight) > 1e-3f)
    {
        flare += gGhosts.SampleLevel(gLinearClamp, uv, 0).rgb;

        const float2 v = LensFlareUvToSensor(uv) - LensFlareUvToSensor(gSunUv);
        const float pixelMm = gSensorSize.x / float(gScreenSize.x);
        flare += Starburst(v, pixelMm) * gStarburstScale * kStarburstWavelength * sunLight;
    }

    gOutput[dispatchId.xy] = float4(scene.rgb + flare * gTint.rgb * gIntensity, scene.a);
}
