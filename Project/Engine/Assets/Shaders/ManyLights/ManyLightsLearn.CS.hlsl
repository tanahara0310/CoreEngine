// ============================================================
// 大量のライトの照明：影のレイの結果を、次のフレームのために覚える
// 升ごと … 光が届いたライトの札（ManyLightsCommon.hlsli の「光が届いたライトの記録」）
// くじの画素ごと … 選んだライトのうち、光が届いた割合（前のフレームとならした値）
// ============================================================

#include "ManyLightsCommon.hlsli"

StructuredBuffer<uint> gTiles : register(t0);
StructuredBuffer<uint> gSamples : register(t1);
StructuredBuffer<uint> gLightGridList : register(t2);
Texture2D<float4> gGBufferMotion : register(t3);
StructuredBuffer<uint> gPreviousLightHistory : register(t4);
Texture2D<float> gPreviousVisibleShare : register(t5);
RWStructuredBuffer<uint> gLightHistory : register(u0);
RWTexture2D<float> gVisibleShare : register(u1);

/// @brief 届いた割合を、今フレームの値へ近づける速さ
static const float kShareBlend = 0.2f;

groupshared uint gsShot[4];     // 影のレイを撃ったライトの札
groupshared uint gsArrived[4];  // 光が届いたライトの札

[numthreads(kManyLightsTileSize, kManyLightsTileSize, 1)]
void main(uint3 groupId : SV_GroupID, uint3 groupThreadId : SV_GroupThreadID, uint groupIndex : SV_GroupIndex)
{
    const uint tileSlot = groupId.y * kManyLightsGroupsPerRow + groupId.x;
    if (groupIndex < 4u)
    {
        gsShot[groupIndex] = 0u;
        gsArrived[groupIndex] = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    const bool hasTile = tileSlot < gTiles[0];
    const uint2 tile = hasTile ? UnpackTile(gTiles[1u + tileSlot]) : uint2(0u, 0u);
    const uint2 samplePixel = tile * kManyLightsTileSize + groupThreadId.xy;
    if (hasTile && all(samplePixel < gSampleSize))
    {
        const uint firstSample = LightSampleOffset(samplePixel);
        float drawn = 0.0f;
        float arrived = 0.0f;
        uint pixelOffset = 0u;
        for (uint k = 0u; k < gSampleCount; ++k)
        {
            const LightSample sample = UnpackLightSample(gSamples[firstSample + k]);
            pixelOffset = sample.pixelOffset;
            if (!sample.valid)
            {
                continue;
            }
            const uint slot = LightHistorySlot(gLightGridList[sample.listIndex]);
            const uint bit = 1u << (slot & 31u);
            InterlockedOr(gsShot[slot >> 5u], bit);
            if (sample.visible)
            {
                InterlockedOr(gsArrived[slot >> 5u], bit);
            }
            if (!sample.fromHidden)
            {
                drawn += float(sample.shares);
                arrived += sample.visible ? float(sample.shares) : 0.0f;
            }
        }

        const uint2 pixel = SampleToScreenPixel(samplePixel, pixelOffset);
        float share = drawn > 0.0f ? arrived / drawn : 0.0f;
        if (gLightHistoryValid != 0u && all(pixel < uint2(gWidth, gHeight)))
        {
            const float2 previous = PreviousPixel(pixel, gGBufferMotion.Load(int3(pixel, 0)).xy) + 0.5f;
            if (all(previous >= 0.0f) && all(previous < float2(gWidth, gHeight)))
            {
                share = lerp(gPreviousVisibleShare.Load(int3(int2(previous) / int(gSampleScale), 0)), share, kShareBlend);
            }
        }
        gVisibleShare[samplePixel] = share;
    }
    GroupMemoryBarrierWithGroupSync();

    if (!hasTile || groupIndex >= 4u)
    {
        return;
    }
    // 前のフレームの同じ所の升の記録を引き継ぐ（画面の外だった所は、どのライトも届くとみなす）
    uint high = 0xffffffffu;
    uint low = 0xffffffffu;
    if (gLightHistoryValid != 0u)
    {
        const uint tileScreenSize = kManyLightsTileSize * gSampleScale;
        const uint2 center = min(tile * tileScreenSize + tileScreenSize / 2u, uint2(gWidth, gHeight) - 1u);
        const float2 previous = PreviousPixel(center, gGBufferMotion.Load(int3(center, 0)).xy);
        if (all(previous >= 0.0f) && all(previous < float2(gWidth, gHeight)))
        {
            const uint2 previousTile = uint2(previous) / tileScreenSize;
            const uint first = (previousTile.y * gTileCountX + previousTile.x) * kLightHistoryWords;
            high = gPreviousLightHistory[first + groupIndex];
            low = gPreviousLightHistory[first + 4u + groupIndex];
        }
    }
    // 届いた札は 3、撃っても届かなかった札は 1 減らす（0 のまま下へは行かない）
    const uint missed = gsShot[groupIndex] & ~gsArrived[groupIndex];
    const uint lessHigh = high & low;
    const uint lessLow = high & ~low;
    high = ((high & ~missed) | (lessHigh & missed)) | gsArrived[groupIndex];
    low = ((low & ~missed) | (lessLow & missed)) | gsArrived[groupIndex];
    const uint first = (tile.y * gTileCountX + tile.x) * kLightHistoryWords;
    gLightHistory[first + groupIndex] = high;
    gLightHistory[first + 4u + groupIndex] = low;
}
