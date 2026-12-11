// ScatterArgs.CS.hlsl
// 入れ物ごとの数を足し上げて行列の置き場を決め、間接描画の引数を書く（1 グループで回す）
#include "ScatterCommon.hlsli"

StructuredBuffer<ScatterCommandGpu> gCommands : register(t0);
RWStructuredBuffer<uint> gCounts : register(u0);
RWStructuredBuffer<uint> gOffsets : register(u1);
RWStructuredBuffer<ScatterIndirectArgs> gArgs : register(u2);

static const uint kScatterMatrixBytes = 256;

[numthreads(64, 1, 1)]
void main(uint3 groupThreadID : SV_GroupThreadID)
{
    if (groupThreadID.x == 0) {
        uint sum = 0;
        for (uint bucket = 0; bucket < gBucketCount; ++bucket) {
            gOffsets[bucket] = sum;
            sum += gCounts[bucket];
        }
    }
    AllMemoryBarrierWithGroupSync();

    for (uint c = groupThreadID.x; c < gCommandCount; c += 64) {
        const ScatterCommandGpu command = gCommands[c];
        const uint offset = gOffsets[command.bucket];
        const uint count = gCounts[command.bucket];
        const uint drawn = offset >= gCapacity ? 0u : min(count, gCapacity - offset);

        const uint byteOffset = drawn > 0 ? offset * kScatterMatrixBytes : 0u;
        const uint low = gMatrixAddress.x + byteOffset;
        const uint high = gMatrixAddress.y + (low < gMatrixAddress.x ? 1u : 0u);

        ScatterIndirectArgs args;
        args.matrixAddress = uint2(low, high);
        args.indexCountPerInstance = command.indexCount;
        args.instanceCount = drawn;
        args.startIndexLocation = command.startIndex;
        args.baseVertexLocation = 0;
        args.startInstanceLocation = 0;
        args.pad = 0;
        gArgs[c] = args;
    }
}
