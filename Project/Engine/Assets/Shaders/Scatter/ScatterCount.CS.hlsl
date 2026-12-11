// ScatterCount.CS.hlsl
// 1 スレッドが 1 個を調べ、描くなら入れ物を選んで数え、入れ物の中の番号を控える
#include "ScatterCommon.hlsli"

StructuredBuffer<ScatterInstance> gInstances : register(t0);
StructuredBuffer<ScatterTypeGpu> gTypes : register(t1);
StructuredBuffer<ScatterDrawableGpu> gDrawables : register(t2);
RWStructuredBuffer<uint> gCounts : register(u0);
RWStructuredBuffer<uint2> gVisible : register(u1); ///< (入れ物の番号, 入れ物の中の番号)

[numthreads(64, 1, 1)]
void main(uint3 dispatchThreadID : SV_DispatchThreadID)
{
    const uint index = dispatchThreadID.x;
    if (index >= gInstanceCount) {
        return;
    }
    const ScatterInstance instance = gInstances[index];
    uint bucket = kScatterHidden;
    const uint drawable = ScatterDrawableIndex(instance, gTypes);
    if (drawable != kScatterHidden) {
        bucket = ScatterSelectBucket(instance, gDrawables[drawable]);
    }
    uint slot = 0;
    if (bucket != kScatterHidden) {
        InterlockedAdd(gCounts[bucket], 1u, slot);
    }
    gVisible[index] = uint2(bucket, slot);
}
