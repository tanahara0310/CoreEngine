// ============================================================
// 大量のライトの照明：ライトの届く升の一覧を作る
// 1 グループ = 升 1 つ・1 スレッド = くじの画素 1 つ。
// ライトの届く画素が 1 つも無い升は、2 枚の絵と、後の段がとなりの升から読む値を空にして、後の段を飛ばす。
// ============================================================

#include "ManyLightsCommon.hlsli"
#include "../Include/Lighting/LightStructures.hlsli"
#include "../Include/Lighting/LightGrid.hlsli"

ConstantBuffer<LightCounts> gLightCounts : register(b1);
Texture2D<float> gSceneDepth : register(t0);
Texture2D<float4> gNormalRoughness : register(t1);
StructuredBuffer<uint> gLightGridCells : register(t2);
RWTexture2D<float4> gDiffuseOutput : register(u0);
RWTexture2D<float4> gSpecularOutput : register(u1);
RWStructuredBuffer<uint> gTiles : register(u2);  // [1] から後ろ = ライトの届く升
RWStructuredBuffer<uint> gCounts : register(u3); // [0] = 升の数 / [1] = 影のレイの数
RWStructuredBuffer<uint> gSamples : register(u4); // くじの画素ごとの、選んだライト
RWStructuredBuffer<uint> gLightHistory : register(u5); // 光が届いたライトの記録（このフレームに書く方）
RWTexture2D<uint> gHistoryGuide : register(u6);  // 重ねた絵が同じ面かを確かめる値（このフレームに書く方。0 = 無し）
RWTexture2D<float4> gDiffuseRest : register(u7);
RWTexture2D<float4> gSpecularRest : register(u8);

groupshared uint gsHasLight;

/// @brief ライトを受ける面が写っていて、格子の升にライトがあるか
bool ReceivesLight(uint2 pixel)
{
    if (any(pixel >= uint2(gWidth, gHeight)))
    {
        return false;
    }
    const float ndcDepth = gSceneDepth.Load(int3(pixel, 0));
    if (IsBackgroundDepth(ndcDepth) || gNormalRoughness.Load(int3(pixel, 0)).a == 0.0f)
    {
        return false;
    }
    const float2 uv = (float2(pixel) + 0.5f) / float2(gWidth, gHeight);
    return gLightGridCells[ScreenLightGridCellAt(gLightCounts, uv, LinearizeViewDepth(ndcDepth, gProjectionZW))] != 0u;
}

[numthreads(kManyLightsTileSize, kManyLightsTileSize, 1)]
void main(uint3 groupId : SV_GroupID, uint groupIndex : SV_GroupIndex, uint3 dispatchThreadId : SV_DispatchThreadID)
{
    if (groupIndex == 0)
    {
        gsHasLight = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    const uint pixelCount = gSampleScale * gSampleScale;
    bool receives = false;
    for (uint offset = 0u; offset < pixelCount && !receives; ++offset)
    {
        receives = ReceivesLight(SampleToScreenPixel(dispatchThreadId.xy, offset));
    }
    if (receives)
    {
        InterlockedOr(gsHasLight, 1u);
    }
    GroupMemoryBarrierWithGroupSync();

    if (gsHasLight == 0u)
    {
        for (uint i = 0u; i < pixelCount; ++i)
        {
            const uint2 pixel = SampleToScreenPixel(dispatchThreadId.xy, i);
            gDiffuseOutput[pixel] = 0.0f.xxxx;
            gSpecularOutput[pixel] = 0.0f.xxxx;
            gHistoryGuide[pixel] = 0u;
        }
        if (all(dispatchThreadId.xy < gSampleSize))
        {
            const uint firstSample = LightSampleOffset(dispatchThreadId.xy);
            for (uint k = 0u; k < gSampleCount; ++k)
            {
                gSamples[firstSample + k] = 0u;
            }
            gDiffuseRest[dispatchThreadId.xy] = 0.0f.xxxx;
            gSpecularRest[dispatchThreadId.xy] = 0.0f.xxxx;
        }
        if (groupIndex < kLightHistoryWords)
        {
            gLightHistory[(groupId.y * gTileCountX + groupId.x) * kLightHistoryWords + groupIndex] = 0xffffffffu;
        }
    }
    else if (groupIndex == 0)
    {
        uint slot;
        InterlockedAdd(gCounts[0], 1u, slot);
        gTiles[1u + slot] = PackTile(groupId.xy);
    }
}
