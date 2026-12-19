// LensFlareComposite.CS.hlsl - レンズフレアの合成
// にじみ（1/2 解像度）と、見えている太陽の明るさに比例するゴースト・光芒・輪を HDR の画面へ足す。

#include "LensFlareCommon.hlsli"

Texture2D<float4> gTexture : register(t0);    // フル解像度の HDR 入力
Texture2D<float4> gGlare : register(t1);      // にじみ（1/2 解像度）
Texture2D<float4> gSunMeasure : register(t2); // 見えている太陽の明るさ（1x1）
RWTexture2D<float4> gOutput : register(u0);
SamplerState gLinearClamp : register(s0);

static const uint kGroupSize = 8;

// ===== ゴーストの並び =====
// 位置は「画面の中心から太陽への向き」に掛ける倍率（負は中心の反対側）。
// 半径は画面の高さを 1 とした長さ。
static const uint kGhostCount = 8;
static const float kGhostPosition[kGhostCount]  = {  0.58f,  0.24f, -0.16f, -0.40f, -0.63f, -0.95f, -1.28f, -1.65f };
static const float kGhostRadius[kGhostCount]    = { 0.010f, 0.026f, 0.018f, 0.050f, 0.030f, 0.105f, 0.064f, 0.160f };
static const float kGhostIntensity[kGhostCount] = {  1.00f,  0.32f,  0.45f,  0.20f,  0.42f,  0.09f,  0.16f,  0.06f };
static const float kGhostPolygon[kGhostCount]   = {  0.0f,   1.0f,   1.0f,   1.0f,   1.0f,   0.0f,   1.0f,   0.0f  };
static const float kGhostRim[kGhostCount]       = {  0.0f,   0.15f,  0.10f,  0.35f,  0.10f,  0.85f,  0.25f,  0.55f };
static const float3 kGhostColor[kGhostCount] =
{
    float3(1.00f, 0.78f, 0.52f), // 琥珀
    float3(0.62f, 1.00f, 0.66f), // 緑
    float3(0.86f, 0.66f, 1.00f), // 紫
    float3(0.58f, 0.96f, 0.86f), // 青緑
    float3(1.00f, 0.72f, 0.46f), // 橙
    float3(0.56f, 0.72f, 1.00f), // 青
    float3(1.00f, 0.64f, 0.86f), // 赤紫
    float3(0.66f, 1.00f, 0.74f), // 緑
};

// 角度方向の 1 次元の値ノイズ（2π で途切れない）
float AngularNoise(float angle, float cells)
{
    const float x = (angle / TWO_PI + 0.5f) * cells;
    const float i = floor(x);
    float f = frac(x);
    f = f * f * (3.0f - 2.0f * f);
    return lerp(HashSine11(fmod(i, cells)), HashSine11(fmod(i + 1.0f, cells)), f);
}

// 真ん中は白に近く、内側の縁が短い波長（青）・外側の縁が長い波長（赤）に色づく淡い虹の色
float3 HaloSpectrum(float t)
{
    const float hue = 0.66f * (1.0f - saturate(t));
    const float3 rgb = saturate(abs(frac(hue + float3(1.0f, 2.0f / 3.0f, 1.0f / 3.0f)) * 6.0f - 3.0f) - 1.0f);
    const float edge = saturate(abs(t * 2.0f - 1.0f));
    return lerp(1.0f, rgb, 0.15f + 0.45f * edge);
}

float3 Ghosts(float2 p, float2 sun)
{
    float3 sum = 0.0f;
    [unroll]
    for (uint i = 0; i < kGhostCount; ++i)
    {
        const float2 center = sun * kGhostPosition[i];
        const float radius = kGhostRadius[i] * gGhostSize;
        const float2 d = (p - center) / radius;
        const float len = length(d);
        if (len > 1.3f)
        {
            continue;
        }

        const float ratio = (kGhostPolygon[i] > 0.5f)
            ? LensFlarePolygonRatio(d, gApertureBlades, gApertureRotation)
            : len;
        const float softness = (kGhostPolygon[i] > 0.5f) ? 0.08f : 0.35f;

        // R は少し大きく・B は少し小さく抜き、縁だけに色のずれを出す
        float3 mask;
        [unroll]
        for (uint ch = 0; ch < 3; ++ch)
        {
            const float scale = 1.0f + gGhostFringe * (1.0f - float(ch));
            mask[ch] = 1.0f - smoothstep(1.0f - softness, 1.0f, ratio / scale);
        }

        // 縁を明るく・中を暗くした輪に近い形
        const float profile = lerp(1.0f, 0.35f + 1.1f * smoothstep(0.45f, 1.0f, ratio), kGhostRim[i]);

        // 太陽に重なるものは太陽のにじみに埋もれるので弱める
        const float toSun = length(center - sun);
        const float nearSun = lerp(0.25f, 1.0f, smoothstep(radius, radius * 3.0f, toSun));

        sum += kGhostColor[i] * mask * (kGhostIntensity[i] * profile * nearSun);
    }
    return sum;
}

float3 Starburst(float2 v, float r)
{
    const float angle = atan2(v.y, v.x) - gApertureRotation;

    // 偶数枚の羽根は枚数と同じ数、奇数枚は 2 倍の数の筋になる
    const float blades = max(round(gApertureBlades), 3.0f);
    const float spikes = (fmod(blades, 2.0f) > 0.5f) ? blades * 2.0f : blades;
    const float seg = TWO_PI / spikes;
    const float nearest = angle - seg * floor(angle / seg + 0.5f);
    const float perp = r * abs(sin(nearest));

    const float core = (gSunRadius * 2.0f) / (r + gSunRadius * 2.0f);
    const float3 lengths = gStarburstLength * float3(1.08f, 1.0f, 0.9f);
    float3 along = saturate(1.0f - r / lengths);
    along *= along;

    const float width = gStarburstWidth * (1.0f + r / max(gStarburstLength * 0.5f, 1e-4f));
    const float3 mainSpikes = exp(-(perp * perp) / (width * width)) * along;

    // 細かい不揃いの筋
    const float noise = AngularNoise(angle, 96.0f) * 0.6f + AngularNoise(angle + 1.7f, 41.0f) * 0.4f;
    float shortAlong = saturate(1.0f - r / (gStarburstLength * 0.45f));
    shortAlong *= shortAlong;
    const float3 fineRays = pow(saturate(noise), 6.0f) * shortAlong * 0.6f;

    return (mainSpikes + fineRays) * core;
}

float3 Halo(float r)
{
    const float dr = (r - gHaloRadius) / max(gHaloWidth, 1e-4f);
    const float ring = exp(-dr * dr * 2.0f);
    return HaloSpectrum(dr * 0.5f + 0.5f) * ring;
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
        // 画面の中心を原点に、画面の高さを 1 とした座標
        const float2 p = LensFlareToAspect(uv - 0.5f);
        const float2 sun = LensFlareToAspect(gSunUv - 0.5f);
        const float2 v = p - sun;
        const float r = length(v);

        float3 lens = Ghosts(p, sun) * gGhostIntensity;
        lens += Starburst(v, r) * gStarburstIntensity;
        lens += Halo(r) * gHaloIntensity;
        flare += lens * sunLight;
    }

    gOutput[dispatchId.xy] = float4(scene.rgb + flare * gTint.rgb * gIntensity, scene.a);
}
