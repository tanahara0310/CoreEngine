// ============================================================
// 大量のライトの照明のお手本の表示：止まっている間、毎フレームの結果を重ねて平均を出す
// ============================================================

#include "ManyLightsCommon.hlsli"

RWTexture2D<float4> gDiffuseMean : register(u0);
RWTexture2D<float4> gSpecularMean : register(u1);
RWTexture2D<float4> gDiffuseOutput : register(u2);
RWTexture2D<float4> gSpecularOutput : register(u3);

/// @brief 今フレームの値を平均に加え、平均を絵へ書き戻す
void AccumulateImage(RWTexture2D<float4> mean, RWTexture2D<float4> image, uint2 pixel)
{
    // a = そのフレームの重み（ManyLightsShade）。平均の絵の a には、重みの合計を置く
    const float4 current = image[pixel];
    const float4 previous = gAccumulatedFrames == 0u ? 0.0f.xxxx : mean[pixel];
    const float weightSum = previous.a + current.a;
    const float3 result = weightSum > 0.0f ? lerp(previous.rgb, current.rgb, current.a / weightSum) : 0.0f.xxx;
    mean[pixel] = float4(result, weightSum);
    image[pixel] = float4(result, current.a > 0.0f ? 1.0f : 0.0f);
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    if (all(dispatchThreadId.xy < uint2(gWidth, gHeight)))
    {
        AccumulateImage(gDiffuseMean, gDiffuseOutput, dispatchThreadId.xy);
        AccumulateImage(gSpecularMean, gSpecularOutput, dispatchThreadId.xy);
    }
}
