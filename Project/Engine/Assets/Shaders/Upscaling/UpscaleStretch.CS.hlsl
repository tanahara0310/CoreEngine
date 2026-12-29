// 小さく描いた絵を、出力の大きさへそのまま引き伸ばす

Texture2D<float4> gInput : register(t0);
RWTexture2D<float4> gOutput : register(u0);
SamplerState gLinearClamp : register(s0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint2 outputSize;
    gOutput.GetDimensions(outputSize.x, outputSize.y);
    if (any(dispatchThreadId.xy >= outputSize))
    {
        return;
    }
    const float2 uv = (float2(dispatchThreadId.xy) + 0.5f) / float2(outputSize);
    gOutput[dispatchThreadId.xy] = gInput.SampleLevel(gLinearClamp, uv, 0.0f);
}
