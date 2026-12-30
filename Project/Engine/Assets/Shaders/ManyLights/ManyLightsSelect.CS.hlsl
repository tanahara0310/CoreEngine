// ============================================================
// 大量のライトの照明：くじの画素ごとに、照らすライトを選ぶ
// 選ばれやすさは、そのライトがこの面を照らしたときの明るさに比例する（影は知らない）。
// 届くライトが選ぶ数以下なら、くじを引かずに全部を選ぶ。
// 影を落とすライトは、影のレイの一覧に載せる。
// ============================================================

#include "ManyLightsCommon.hlsli"
#include "ManyLightsSurface.hlsli"

StructuredBuffer<uint> gTiles : register(t9);     // [0] = 数 / [1] から後ろ = ライトの届く升
RWStructuredBuffer<uint> gSamples : register(u0); // PackLightSample の並び
RWStructuredBuffer<uint> gRays : register(u1);    // [1] から後ろ = 影のレイ（PackShadowRay）
RWStructuredBuffer<uint> gCounts : register(u2);  // [1] = 影のレイの数

/// @brief これより暗いライトは選ばない
static const float kMinLightWeight = 1.0e-4f;

// くじの札に載せる、ライトの性質の印（下の 10 ビットはライトの列の添字）
static const uint kTicketListMask = 1023u;
static const uint kTicketCastsShadow = 1u << 10u;
static const uint kTicketHasSize = 1u << 11u; // 光る面に大きさがある（同じライトへ何本撃っても無駄にならない）

/// @brief 同時に 4 本引くくじ
struct Lottery
{
    uint4 ticket;
    float4 weight;
    float4 random;
};

Lottery BeginLottery(float4 random)
{
    Lottery lottery;
    lottery.ticket = 0u.xxxx;
    lottery.weight = 0.0f.xxxx;
    lottery.random = random;
    return lottery;
}

/// @brief ライトを 1 灯加える（それまでの全部との明るさの割合で当たりを入れ替え、乱数は使った分を伸ばして使い回す）
void AddToLottery(inout Lottery lottery, uint ticket, float weight, float weightSum)
{
    const float chance = weight / weightSum;
    const bool4 wins = lottery.random < chance.xxxx;
    lottery.ticket = select(wins, ticket.xxxx, lottery.ticket);
    lottery.weight = select(wins, weight.xxxx, lottery.weight);
    lottery.random = min(select(wins, lottery.random / chance, (lottery.random - chance) / max(1.0f - chance, 1.0e-7f)),
        0.99999994f);
}

[numthreads(kManyLightsTileSize, kManyLightsTileSize, 1)]
void main(uint3 groupId : SV_GroupID, uint3 groupThreadId : SV_GroupThreadID)
{
    const uint tileSlot = groupId.y * kManyLightsGroupsPerRow + groupId.x;
    if (tileSlot >= gTiles[0])
    {
        return;
    }
    const uint2 samplePixel = UnpackTile(gTiles[1u + tileSlot]) * kManyLightsTileSize + groupThreadId.xy;
    const bool inside = all(samplePixel < gSampleSize);

    // 受け持つ画素を順に見て、ライトを受ける面が写っている最初の画素を代表にする
    LitSurface surface = (LitSurface)0;
    uint pixelOffset = 0u;
    bool lit = false;
    if (inside)
    {
        const uint firstOffset = FirstSampleOffset(samplePixel);
        const uint pixelCount = gSampleScale * gSampleScale;
        for (uint i = 0u; i < pixelCount && !lit; ++i)
        {
            pixelOffset = (firstOffset + i) % pixelCount;
            const uint2 pixel = SampleToScreenPixel(samplePixel, pixelOffset);
            lit = all(pixel < uint2(gWidth, gHeight)) && LoadLitSurface(pixel, surface);
        }
    }

    // 本数ぶんの乱数は、[0,1) を等分した所へ 1 つずつ置く
    const float noise = ManyLightsNoise(samplePixel, kManyLightsSelectSequence).x;
    const float strata = 1.0f / float(gSampleCount);
    const bool drawsMore = gSampleCount > 4u;
    Lottery lottery = BeginLottery(frac(noise + strata * float4(0.0f, 1.0f, 2.0f, 3.0f)));
    Lottery lotteryMore = BeginLottery(frac(noise + strata * float4(4.0f, 5.0f, 6.0f, 7.0f)));
    // 届くライトの、初めの 8 灯
    uint4 firstTickets = 0u.xxxx;
    uint4 firstTicketsMore = 0u.xxxx;
    uint lightCount = 0u;
    float weightSum = 0.0f;
    if (lit)
    {
        LightGridCursor cursor = BeginScreenLightGrid(gLightGridCells, gLightCounts, surface.position);
        uint listIndex;
        [loop]
        while (NextGridLight(gLightGridCells, cursor, listIndex))
        {
            const LocalLight light = gLocalLights[gLightGridList[listIndex]];
            LocalLightSample arrived;
            if (!SampleLocalLight(light, surface.position, kLocalLightMinDistance, arrived))
            {
                continue;
            }
            const float weight = LightRadianceWeight(surface, ShadeLocalLight(surface, light, arrived));
            if (!(weight > kMinLightWeight))
            {
                continue;
            }
            const bool hasSize = LocalLightType(light) == kLightTypeArea || light.sourceRadius > 0.0f;
            const uint ticket = listIndex | ((light.flags & kLocalLightCastsShadow) != 0u ? kTicketCastsShadow : 0u)
                | (hasSize ? kTicketHasSize : 0u);
            firstTickets = select(lightCount.xxxx == uint4(0u, 1u, 2u, 3u), ticket.xxxx, firstTickets);
            weightSum += weight;
            AddToLottery(lottery, ticket, weight, weightSum);
            if (drawsMore)
            {
                firstTicketsMore = select(lightCount.xxxx == uint4(4u, 5u, 6u, 7u), ticket.xxxx, firstTicketsMore);
                AddToLottery(lotteryMore, ticket, weight, weightSum);
            }
            ++lightCount;
        }
    }

    // 選んだ結果を並べる
    uint tickets[kManyLightsMaxSamples];
    float weights[kManyLightsMaxSamples];
    const bool takesAll = lightCount <= gSampleCount;
    uint k;
    [unroll]
    for (k = 0u; k < 4u; ++k)
    {
        tickets[k] = takesAll ? firstTickets[k] : lottery.ticket[k];
        weights[k] = takesAll ? (k < lightCount ? 1.0f : 0.0f) : weightSum * strata / lottery.weight[k];
        tickets[k + 4u] = takesAll ? firstTicketsMore[k] : lotteryMore.ticket[k];
        weights[k + 4u] = takesAll ? (k + 4u < lightCount ? 1.0f : 0.0f) : weightSum * strata / lotteryMore.weight[k];
    }
    if (!takesAll)
    {
        // 光る面に大きさの無いライトは、何本引いても同じ影になるので 1 本にまとめる
        for (k = 1u; k < gSampleCount; ++k)
        {
            for (uint j = 0u; j < k; ++j)
            {
                if (tickets[j] == tickets[k] && weights[j] > 0.0f && (tickets[k] & kTicketHasSize) == 0u)
                {
                    weights[j] += weights[k];
                    weights[k] = 0.0f;
                    break;
                }
            }
        }
    }

    uint rayMask = 0u;
    if (inside)
    {
        const uint firstSample = LightSampleOffset(samplePixel);
        for (k = 0u; k < gSampleCount; ++k)
        {
            LightSample sample;
            sample.listIndex = tickets[k] & kTicketListMask;
            sample.pixelOffset = pixelOffset;
            sample.valid = lit && weights[k] > 0.0f;
            const bool shoots = sample.valid && (tickets[k] & kTicketCastsShadow) != 0u;
            sample.visible = sample.valid && !shoots;
            sample.weight = sample.valid ? weights[k] : 0.0f;
            gSamples[firstSample + k] = PackLightSample(sample);
            rayMask |= shoots ? 1u << k : 0u;
        }
    }

    // 影を落とすライトを、レイの一覧へ詰める
    const uint rayCount = countbits(rayMask);
    const uint waveRayCount = WaveActiveSum(rayCount);
    if (waveRayCount > 0u)
    {
        uint first = 0u;
        if (WaveIsFirstLane())
        {
            InterlockedAdd(gCounts[1], waveRayCount, first);
        }
        uint slot = WaveReadLaneFirst(first) + WavePrefixSum(rayCount);
        while (rayMask != 0u)
        {
            gRays[1u + slot] = PackShadowRay(samplePixel, firstbitlow(rayMask));
            rayMask &= rayMask - 1u;
            ++slot;
        }
    }
}
