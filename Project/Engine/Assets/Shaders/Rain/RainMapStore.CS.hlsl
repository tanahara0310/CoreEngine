// ============================================================
// 雨の地図 3：区画の中身を地図へ写す
// ============================================================

#include "../Include/Rain/RainMapUpdate.hlsli"

StructuredBuffer<float> gSource : register(t0);
RWTexture2D<float> gRainMapOutput : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const int2 texel = RainTileOrigin(dispatchThreadId.z) + int2(dispatchThreadId.xy);
    gRainMapOutput[uint2(texel) & (kRainMapResolution - 1)] =
        gSource[RainWorkIndex(dispatchThreadId.z, dispatchThreadId.xy + kRainMapTileMargin)];
}
