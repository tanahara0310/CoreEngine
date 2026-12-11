// ScatterWrite.CS.hlsl
// 描く個体ごとに、記録からモデルの頂点シェーダーが読む行列を作って置き場へ書く
#include "ScatterCommon.hlsli"

StructuredBuffer<ScatterInstance> gInstances : register(t0);
RWStructuredBuffer<uint2> gVisible : register(u0);
RWStructuredBuffer<uint> gOffsets : register(u1);
RWStructuredBuffer<ScatterMatrices> gMatrices : register(u2);

[numthreads(64, 1, 1)]
void main(uint3 dispatchThreadID : SV_DispatchThreadID)
{
    const uint index = dispatchThreadID.x;
    if (index >= gInstanceCount) {
        return;
    }
    const uint2 visible = gVisible[index];
    if (visible.x == kScatterHidden) {
        return;
    }
    const uint slot = gOffsets[visible.x] + visible.y;
    if (slot >= gCapacity) {
        return;
    }
    gMatrices[slot] = ScatterBuildMatrices(gInstances[index]);
}
