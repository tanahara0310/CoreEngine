// LensFlareGlareDown.CS.hlsl - にじみの段を 1 つ下げる（1/2 解像度へ 4x4 の平均）

Texture2D<float4> gInput : register(t0);
RWTexture2D<float4> gOutput : register(u0);

cbuffer LensFlareGlareStep : register(b0)
{
    uint2 gOutputSize; // 出力の解像度
    uint2 gInputSize;  // 入力の解像度
    float gTail;       // 上る段で下の段に掛ける重み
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

    const int2 maxCoord = int2(gInputSize) - 1;
    const int2 base = int2(dispatchId.xy) * 2;

    float3 sum = 0.0f;
    [unroll]
    for (int y = -1; y <= 2; ++y)
    {
        [unroll]
        for (int x = -1; x <= 2; ++x)
        {
            sum += gInput.Load(int3(clamp(base + int2(x, y), int2(0, 0), maxCoord), 0)).rgb;
        }
    }

    gOutput[dispatchId.xy] = float4(sum * (1.0f / 16.0f), 1.0f);
}
