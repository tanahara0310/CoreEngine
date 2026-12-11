// ScatterReset.CS.hlsl
// 入れ物ごとの数を 0 に戻す
#include "ScatterCommon.hlsli"

RWStructuredBuffer<uint> gCounts : register(u0);

[numthreads(64, 1, 1)]
void main(uint3 dispatchThreadID : SV_DispatchThreadID)
{
    if (dispatchThreadID.x < gBucketCount) {
        gCounts[dispatchThreadID.x] = 0;
    }
}
