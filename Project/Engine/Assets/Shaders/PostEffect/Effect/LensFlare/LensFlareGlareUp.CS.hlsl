// LensFlareGlareUp.CS.hlsl - にじみの段を 1 つ上げる
// 下の段（半分の解像度）を双線形の 3x3 テントで広げて重みを掛け、同じ解像度の段へ足す。

Texture2D<float4> gLower : register(t0);
Texture2D<float4> gSame : register(t1);
RWTexture2D<float4> gOutput : register(u0);
SamplerState gLinearClamp : register(s0);

cbuffer LensFlareGlareStep : register(b0)
{
    uint2 gOutputSize; // 出力の解像度
    uint2 gInputSize;  // gLower の解像度
    float gTail;       // 下の段に掛ける重み
    float3 gStepPad;
};

static const uint kGroupSize = 8;

[numthreads(kGroupSize, kGroupSize, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    if (dispatchId.x >= gOutputSize.x || dispatchId.y >= gOutputSize.y)
    {
        return;
    }

    const float2 uv = (float2(dispatchId.xy) + 0.5f) / float2(gOutputSize);
    const float2 texel = 1.0f / float2(gInputSize);

    // 3x3 のテント（1 2 1 / 2 4 2 / 1 2 1）/ 16
    float3 lower = 0.0f;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            const float w = (2.0f - abs(float(x))) * (2.0f - abs(float(y)));
            lower += gLower.SampleLevel(gLinearClamp, uv + float2(x, y) * texel, 0).rgb * w;
        }
    }
    lower *= 1.0f / 16.0f;

    const float3 same = gSame.Load(int3(dispatchId.xy, 0)).rgb;
    gOutput[dispatchId.xy] = float4(lower * gTail + same, 1.0f);
}
