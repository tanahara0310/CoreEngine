// LensFlareComposite.CS.hlsl - レンズフレアの合成
// にじみ（1/2 解像度）と、見えている太陽の明るさに比例するゴースト・光芒・輪を HDR の画面へ足す。

#include "LensFlareCommon.hlsli"

Texture2D<float4> gTexture : register(t0);    // フル解像度の HDR 入力
Texture2D<float4> gGlare : register(t1);      // にじみ（1/2 解像度）
Texture2D<float4> gSunMeasure : register(t2); // 見えている太陽の明るさ（1x1）
RWTexture2D<float4> gOutput : register(u0);
SamplerState gLinearClamp : register(s0);

static const uint kGroupSize = 8;

// ゴーストに残す太陽の色の割合（残りは太陽の明るさだけを使う）
static const float kGhostSunHue = 0.15f;

// ===== ゴーストの並び =====
// 位置は「画面の中心から太陽への向き」に掛ける倍率（負は中心の反対側）。
// 半径は画面の高さを 1 とした長さ。大きいゴーストほど暗い。
// 色はレンズの反射止めの膜の色（淡い緑が多く、紫と琥珀が混じる）。
static const uint kGhostCount = 8;
static const float kGhostPosition[kGhostCount]  = {  0.62f,  0.30f, -0.12f, -0.36f, -0.56f, -0.82f, -1.12f, -1.48f };
static const float kGhostRadius[kGhostCount]    = { 0.016f, 0.042f, 0.026f, 0.070f, 0.020f, 0.110f, 0.048f, 0.150f };
static const float kGhostIntensity[kGhostCount] = {  0.50f,  0.16f,  0.30f,  0.10f,  0.42f,  0.06f,  0.14f,  0.045f };
static const float3 kGhostColor[kGhostCount] =
{
    float3(0.72f, 1.00f, 0.74f), // 淡い緑
    float3(0.70f, 1.00f, 0.86f), // 淡い青緑
    float3(0.90f, 0.80f, 1.00f), // 淡い紫
    float3(0.70f, 1.00f, 0.72f), // 淡い緑
    float3(1.00f, 0.90f, 0.72f), // 淡い琥珀
    float3(0.70f, 0.98f, 0.90f), // 淡い青緑
    float3(0.74f, 1.00f, 0.72f), // 淡い緑
    float3(0.80f, 1.00f, 0.80f), // 淡い緑
};

// 真ん中は白に近く、内側の縁が短い波長（青）・外側の縁が長い波長（赤）にわずかに色づく輪の色
float3 HaloSpectrum(float t)
{
    const float hue = 0.66f * (1.0f - saturate(t));
    const float3 rgb = saturate(abs(frac(hue + float3(1.0f, 2.0f / 3.0f, 1.0f / 3.0f)) * 6.0f - 3.0f) - 1.0f);
    const float edge = saturate(abs(t * 2.0f - 1.0f));
    return lerp(1.0f, rgb, 0.1f + 0.3f * edge);
}

float3 Ghosts(float2 p, float2 sun)
{
    // 丸は縁を広くぼかし、絞りの多角形へ寄せるほど縁を締めて角を見せる
    const float featherStart = lerp(0.4f, 0.7f, gGhostPolygon);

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

        const float ratio = (gGhostPolygon > 0.0f)
            ? lerp(len, LensFlarePolygonRatio(d, gApertureBlades, gApertureRotation), gGhostPolygon)
            : len;

        // R は少し大きく・B は少し小さく抜き、縁だけに色のずれを出す
        float3 mask;
        [unroll]
        for (uint ch = 0; ch < 3; ++ch)
        {
            const float scale = 1.0f + gGhostFringe * (1.0f - float(ch));
            mask[ch] = 1.0f - smoothstep(featherStart, 1.0f, ratio / scale);
        }

        // 中ほどはほぼ一定で、外へ向かって少しずつ暗くなる
        const float body = 1.0f - 0.3f * saturate(ratio * ratio);

        // 太陽に重なるものは太陽のにじみに埋もれるので弱める
        const float toSun = length(center - sun);
        const float nearSun = lerp(0.25f, 1.0f, smoothstep(radius, radius * 3.0f, toSun));

        sum += kGhostColor[i] * mask * (kGhostIntensity[i] * body * nearSun);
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

    // 筋の太さは根元が gStarburstWidth で、先へ行くほど少し太る
    const float width = gStarburstWidth * (1.0f + r / max(gStarburstLength, 1e-4f));
    const float across = exp(-(perp * perp) / (width * width));

    // 明るさは太陽から離れるほど距離の 2 乗で弱まり、長さの先で消える。長い波長ほど遠くまで届く
    const float r0 = gSunRadius * 1.5f;
    const float falloff = r0 / (r0 + r);
    const float3 reach = max(gStarburstLength, 1e-4f) * float3(1.12f, 1.0f, 0.86f);
    const float3 fade = 1.0f - smoothstep(0.2f * reach, reach, r);
    return across * falloff * falloff * fade;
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

        float3 lens = 0.0f;
        if (gGhostIntensity > 0.0f)
        {
            const float3 ghostLight = lerp(Luminance(sunLight).xxx, sunLight, kGhostSunHue);
            flare += Ghosts(p, sun) * ghostLight * gGhostIntensity;
        }
        if (gStarburstIntensity > 0.0f)
        {
            lens += Starburst(v, r) * gStarburstIntensity;
        }
        if (gHaloIntensity > 0.0f)
        {
            lens += Halo(r) * gHaloIntensity;
        }
        flare += lens * sunLight;
    }

    gOutput[dispatchId.xy] = float4(scene.rgb + flare * gTint.rgb * gIntensity, scene.a);
}
