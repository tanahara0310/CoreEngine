// ============================================================
// 動く光の照り返し（DDGI）：距離の画像の画素ごとに、効くレイとその重みの表を作る
// 表はフレームに 1 回作り、このフレームに測る全部の点で同じ表を引く。
// 1 スレッド = 距離の画像の内側の 1 画素。表の 1 行 = (x = 0 に本数、x = 1〜 に (レイの番号, 重み))。
// ============================================================

#include "DDGIUpdate.hlsli"

ConstantBuffer<DDGIVolume> gDDGIVolume : register(b1);

RWTexture2D<float2> gDDGIDistanceWeights : register(u0);

[numthreads(64, 1, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint interior = kDDGIDistanceTexels - 2;
    const uint texelIndex = dispatchThreadId.x;
    if (texelIndex >= interior * interior)
    {
        return;
    }
    const uint2 texel = uint2(1 + texelIndex % interior, 1 + texelIndex / interior);
    const float3 texelDirection = DDGITexelDirection(texel, kDDGIDistanceTexels);

    const uint rayCount = min(gDDGIVolume.raysPerProbe, kDDGIMaxRaysPerProbe);
    uint count = 0;
    for (uint i = 0; i < rayCount && count < kDDGIDistanceWeightEntries; ++i)
    {
        const float cosine = dot(texelDirection, DDGIRayDirection(i, rayCount, gRayRotation));
        if (cosine > kDDGIDistanceWeightCutoff)
        {
            gDDGIDistanceWeights[uint2(1 + count, texelIndex)] = float2(float(i), pow(cosine, kDDGIDistanceSharpness));
            ++count;
        }
    }
    gDDGIDistanceWeights[uint2(0, texelIndex)] = float2(float(count), 0.0f);
}
