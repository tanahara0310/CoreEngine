// ============================================================
// 動く光の照り返し（DDGI）：距離の画像の画素ごとに、効くレイとその重みの表を作る
// 表はフレームに 1 回作り、このフレームに測る全部の点で同じ表を引く。
// 1 スレッド = 距離の画像の内側の 1 画素。表の 1 行 = (x = 0 に本数、x = 1〜 に (レイの番号, 重み))。
// ============================================================

#include "../../Include/Lighting/DDGICommon.hlsli"

cbuffer DDGIUpdateConstants : register(b0)
{
    float4x4 gRayRotation;   // このフレームのレイの向きの回し方
    uint gUpdateStart;       // このフレームに測る最初の点の通し番号
    uint gUpdateCount;       // このフレームに測る点の数
    uint gTotalProbeCount;   // 全段の点の数
    float gHysteresis;       // 前の値を残す割合
    float gMaxRayDistance;   // レイの長さ [m]
    float gBackfaceRatio;    // 裏に当たったレイがこの割合を超えた点は照り返しを測り直さない
    float gSkyMip;           // 空へ抜けたレイが読む空のキューブマップのミップ
    uint gPad0_;
};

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
