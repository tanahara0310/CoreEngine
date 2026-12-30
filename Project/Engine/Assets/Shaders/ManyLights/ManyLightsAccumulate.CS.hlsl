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
    const float4 current = image[pixel];
    const float4 result = gAccumulatedFrames == 0u
        ? current : lerp(mean[pixel], current, 1.0f / float(gAccumulatedFrames + 1u));
    mean[pixel] = result;
    image[pixel] = result;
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
