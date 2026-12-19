// LensFlareGhosts.CS.hlsl - ゴースト（レンズの面で 2 回反射した太陽の像）を 1/2 解像度で描く
// ゴーストごとに、センサーの位置から各面を通る高さへの一次式（縁ごと・色ごと）を受け取り、
// 縁の内側を、太陽の円と収差の広がりでぼかして塗る。明るさは見えている太陽の明るさに比例する。

#include "LensFlareCommon.hlsli"

static const uint kMaxGhosts = 24;
static const uint kChannelCount = 3;
static const uint kMaxConstraints = 4;

// C++ 側 LensFlare::GhostConstants と同じ並び
cbuffer LensFlareGhostParams : register(b1)
{
    float4 gGhostBound[kMaxGhosts];   // xy = 外接円の中心 [mm]、z = 半径 [mm]、w = 縁の数
    float4 gGhostColor[kMaxGhosts];   // rgb = 見えている太陽の明るさに掛ける倍率、w = 1 なら色ごとに形を求める
    float4 gGhostBlur[kMaxGhosts];    // xyz = 縁のぼけの楕円（半径の 2 乗の行列 xx・xy・yy）[mm^2]
    float4 gGhostMatrix[kMaxGhosts * kChannelCount * kMaxConstraints]; // 2x2 の行列（行の順）
    float4 gGhostOffset[kMaxGhosts * kChannelCount * kMaxConstraints]; // xy = 定数の項、z = 1 なら絞りの多角形
};

Texture2D<float4> gSunMeasure : register(t0); // 見えている太陽の明るさ（1x1）
RWTexture2D<float4> gOutput : register(u0);

static const uint kGroupSize = 8;

// 1 つのゴーストの 1 色の、位置 x [mm] での塗りの割合
float GhostCoverage(uint ghost, uint channel, uint count, float2 x, float3 blur, float pixelMm)
{
    float distance[kMaxConstraints];
    float width[kMaxConstraints];
    float edge[kMaxConstraints];
    float2 normal[kMaxConstraints];
    float coverage = 1.0f;

    [unroll]
    for (uint c = 0; c < kMaxConstraints; ++c)
    {
        distance[c] = 1e6f;
        width[c] = 1.0f;
        edge[c] = 1.0f;
        normal[c] = 0.0f;
        if (c < count && coverage > 0.0f)
        {
            const uint slot = (ghost * kChannelCount + channel) * kMaxConstraints + c;
            const float4 m = gGhostMatrix[slot];
            const float4 o = gGhostOffset[slot];
            const float2 u = float2(dot(m.xy, x), dot(m.zw, x)) + o.xy;

            float level;
            float2 gradient;
            if (o.z > 0.5f)
            {
                level = LensFlareApertureLevel(u, gradient);
            }
            else
            {
                level = length(u);
                gradient = u / max(level, 1e-6f);
            }

            // 縁までの距離 [mm] と縁の向き
            const float2 gradientX = float2(m.x * gradient.x + m.z * gradient.y, m.y * gradient.x + m.w * gradient.y);
            const float gradientLength = max(length(gradientX), 1e-6f);
            normal[c] = gradientX / gradientLength;
            distance[c] = (1.0f - level) / gradientLength;

            // ぼけの楕円を縁の向きに測った幅
            const float2 n = normal[c];
            const float spread = n.x * n.x * blur.x + 2.0f * n.x * n.y * blur.y + n.y * n.y * blur.z;
            width[c] = 2.0f * sqrt(max(spread, 0.0f)) + pixelMm;
            edge[c] = saturate(distance[c] / width[c] + 0.5f);
            coverage *= edge[c];
        }
    }
    if (coverage <= 0.0f)
    {
        return 0.0f;
    }

    // 向かい合う 2 本の縁に挟まれた細い所は、挟まれた幅とぼけの幅の比まで暗くする
    [unroll]
    for (uint i = 0; i < kMaxConstraints; ++i)
    {
        [unroll]
        for (uint j = i + 1; j < kMaxConstraints; ++j)
        {
            if (j < count)
            {
                const float facing = saturate(-dot(normal[i], normal[j]));
                const float pair = edge[i] * edge[j];
                if (facing > 0.0f && pair > 0.0f)
                {
                    const float w = 0.5f * (width[i] + width[j]);
                    const float halfWidth = 0.5f * w;
                    const float strip = saturate((min(distance[i], halfWidth) + min(distance[j], halfWidth)) / w);
                    coverage *= 1.0f - facing * (1.0f - min(strip / pair, 1.0f));
                }
            }
        }
    }
    return smoothstep(0.0f, 1.0f, coverage);
}

[numthreads(kGroupSize, kGroupSize, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    if (dispatchId.x >= gSourceSize.x || dispatchId.y >= gSourceSize.y)
    {
        return;
    }

    float3 sum = 0.0f;
    const float3 sunLight = gSunMeasure.Load(int3(0, 0, 0)).rgb;
    if (Luminance(sunLight) > 1e-3f)
    {
        const float2 uv = (float2(dispatchId.xy) + 0.5f) / float2(gSourceSize);
        const float2 x = LensFlareUvToSensor(uv);
        const float pixelMm = gSensorSize.x / float(gSourceSize.x);

        for (uint g = 0; g < gGhostCount; ++g)
        {
            const float4 bound = gGhostBound[g];
            const float2 d = x - bound.xy;
            if (dot(d, d) > bound.z * bound.z)
            {
                continue;
            }
            const uint count = (uint)bound.w;
            const float3 blur = gGhostBlur[g].xyz;
            const float4 color = gGhostColor[g];
            float3 coverage;
            [branch]
            if (color.w > 0.5f)
            {
                [unroll]
                for (uint ch = 0; ch < kChannelCount; ++ch)
                {
                    coverage[ch] = GhostCoverage(g, ch, count, x, blur, pixelMm);
                }
            }
            else
            {
                coverage = GhostCoverage(g, 1, count, x, blur, pixelMm);
            }
            sum += color.rgb * coverage;
        }
        sum *= sunLight * gGhostScale;
    }
    gOutput[dispatchId.xy] = float4(sum, 1.0f);
}
