// ============================================================
// 大量のライトの照明：数えた数から、間接ディスパッチの引数を書く
// ============================================================

#include "ManyLightsCommon.hlsli"

cbuffer ManyLightsArgumentsConstants : register(b1)
{
    uint gCounterIndex;   // 読む数の番号（gCounts）
    uint gItemsPerGroup;  // 1 グループが受け持つ数
    uint gGroupsPerItem;  // 1 つに起動するグループの数
    uint gArgumentOffset; // 引数を書く先頭の番号
    uint gResetsCounters; // 1 = 読んだ後、次のフレームのために全部の数を 0 へ戻す
    float3 gPad1_;
};

RWStructuredBuffer<uint> gList : register(u0);      // [0] に数を書く一覧
RWStructuredBuffer<uint> gCounts : register(u1);
RWStructuredBuffer<uint> gArguments : register(u2); // 4 つずつ = グループの数 3 つと、数

[numthreads(1, 1, 1)]
void main()
{
    const uint count = gCounts[gCounterIndex];
    gList[0] = count;
    const uint groupCount = (count * gGroupsPerItem + gItemsPerGroup - 1u) / gItemsPerGroup;
    gArguments[gArgumentOffset] = min(groupCount, kManyLightsGroupsPerRow);
    gArguments[gArgumentOffset + 1u] = (groupCount + kManyLightsGroupsPerRow - 1u) / kManyLightsGroupsPerRow;
    gArguments[gArgumentOffset + 2u] = 1u;
    gArguments[gArgumentOffset + 3u] = count;
    if (gResetsCounters != 0u)
    {
        gCounts[0] = 0u;
        gCounts[1] = 0u;
    }
}
