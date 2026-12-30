// ============================================================
// 大量のライトの照明：くじの画素ごとに、照らすライトを選ぶ
// 選ばれやすさは、そのライトがこの面を照らしたときの明るさに比例する。
// 前のフレームで光が届いたライトと、届かなかったライトは、別々のくじにする。届かなかったライトは
// たまに 1 本だけ選んで、また届くようになっていないかを確かめる。
// 届くライトが選ぶ数以下なら、くじを引かずに全部を選ぶ。
// 「影が無いときの明るさの合計」と「くじで選んだ分の合計」の差も書き出し、照らす段で足して、
// 影の無い所のくじの当たり外れを打ち消す。
// 影を落とすライトは、影のレイの一覧に載せる。
// ============================================================

#include "ManyLightsCommon.hlsli"
#include "ManyLightsSurface.hlsli"

StructuredBuffer<uint> gTiles : register(t9);     // [0] = 数 / [1] から後ろ = ライトの届く升
StructuredBuffer<uint> gLightHistory : register(t10); // 前のフレームで光が届いたライトの記録
Texture2D<float> gVisibleShare : register(t11);   // 前のフレームの、選んだライトのうち光が届いた割合（くじの画素ごと）
RWStructuredBuffer<uint> gSamples : register(u0); // PackLightSample の並び
RWStructuredBuffer<uint> gRays : register(u1);    // [1] から後ろ = 影のレイ（PackShadowRay）
RWStructuredBuffer<uint> gCounts : register(u2);  // [1] = 影のレイの数
RWTexture2D<float4> gDiffuseRest : register(u3);  // rgb = くじの当たり外れを打ち消す分（拡散）/ a = 光のうち、動いたライトの割合
RWTexture2D<float4> gSpecularRest : register(u4); // 同じく、つや

/// @brief これより暗いライトは選ばない
static const float kMinLightWeight = 1.0e-4f;
/// @brief 光が届かなかったライトのくじへ回す本数の割合の上限
static const float kHiddenShare = 0.2f;
/// @brief つやの打ち消しを効かせる粗さ（左以下 = 効かせない・右以上 = 全部）
static const float2 kSpecularRestRoughness = float2(0.1f, 0.3f);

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

/// @brief 光が届かなかったライトのくじ（1 本だけ引く）
struct HiddenLottery
{
    uint ticket;
    float weight;
    float weightSum;
    float random;
};

void AddToHiddenLottery(inout HiddenLottery lottery, uint ticket, float weight)
{
    lottery.weightSum += weight;
    const float chance = weight / lottery.weightSum;
    if (lottery.random < chance)
    {
        lottery.ticket = ticket;
        lottery.weight = weight;
        lottery.random /= chance;
    }
    else
    {
        lottery.random = (lottery.random - chance) / max(1.0f - chance, 1.0e-7f);
    }
    lottery.random = min(lottery.random, 0.99999994f);
}

groupshared uint gsVisibleLights[4]; // 前のフレームで光が届いたライトの札（まわりの升も合わせた物）

/// @brief 前のフレームの同じ所のまわり 2x2 の升から、光が届いたライトの札を集める
void LoadVisibleLights(uint2 tile)
{
    uint4 visible = 0xffffffffu.xxxx;
    if (gLightHistoryValid != 0u)
    {
        const uint tileScreenSize = kManyLightsTileSize * gSampleScale;
        const uint2 center = min(tile * tileScreenSize + tileScreenSize / 2u, uint2(gWidth, gHeight) - 1u);
        const float2 previous = PreviousPixel(center, gGBufferMotion.Load(int3(center, 0)).xy);
        const int2 tileCount = int2(gTileCountX, (gSampleSize.y + kManyLightsTileSize - 1u) / kManyLightsTileSize);
        const int2 base = int2(floor(previous / float(tileScreenSize) - 0.5f));
        uint4 found = 0u.xxxx;
        for (int i = 0; i < 4; ++i)
        {
            const int2 neighbor = clamp(base + int2(i & 1, i >> 1), int2(0, 0), tileCount - 1);
            const uint first = (uint(neighbor.y) * gTileCountX + uint(neighbor.x)) * kLightHistoryWords;
            found |= uint4(gLightHistory[first], gLightHistory[first + 1u], gLightHistory[first + 2u], gLightHistory[first + 3u])
                | uint4(gLightHistory[first + 4u], gLightHistory[first + 5u], gLightHistory[first + 6u], gLightHistory[first + 7u]);
        }
        // 前のフレームで画面の外だった所は、どのライトも届くとみなす
        if (all(previous >= 0.0f) && all(previous < float2(gWidth, gHeight)))
        {
            visible = found;
        }
    }
    for (uint word = 0u; word < 4u; ++word)
    {
        gsVisibleLights[word] = visible[word];
    }
}

/// @brief 前のフレームで光が届いたライトか
bool WasVisible(uint lightRow)
{
    const uint slot = LightHistorySlot(lightRow);
    return (gsVisibleLights[slot >> 5u] & (1u << (slot & 31u))) != 0u;
}

/// @brief くじの当たり外れを打ち消す分を求める（影が無いときの合計 - くじで選んだ分の合計）
LightRadiance LotteryRest(LitSurface surface, LightRadiance total, uint tickets[kManyLightsMaxSamples],
    float weights[kManyLightsMaxSamples], uint count)
{
    for (uint k = 0u; k < count; ++k)
    {
        LocalLightSample arrived;
        const LocalLight light = gLocalLights[gLightGridList[tickets[k] & kTicketListMask]];
        if (weights[k] > 0.0f && SampleLocalLight(light, surface.position, kLocalLightMinDistance, arrived))
        {
            const LightRadiance radiance = ShadeLocalLight(surface, light, arrived);
            total.diffuse -= radiance.diffuse * weights[k];
            total.specular -= radiance.specular * weights[k];
        }
    }
    return total;
}

[numthreads(kManyLightsTileSize, kManyLightsTileSize, 1)]
void main(uint3 groupId : SV_GroupID, uint3 groupThreadId : SV_GroupThreadID, uint groupIndex : SV_GroupIndex)
{
    const uint tileSlot = groupId.y * kManyLightsGroupsPerRow + groupId.x;
    const bool hasTile = tileSlot < gTiles[0];
    const uint2 tile = hasTile ? UnpackTile(gTiles[1u + tileSlot]) : uint2(0u, 0u);
    if (groupIndex == 0u && hasTile)
    {
        LoadVisibleLights(tile);
    }
    GroupMemoryBarrierWithGroupSync();
    if (!hasTile)
    {
        return;
    }
    const uint2 samplePixel = tile * kManyLightsTileSize + groupThreadId.xy;
    const bool inside = all(samplePixel < gSampleSize);

    // 受け持つ画素を順に見て、ライトを受ける面が写っている最初の画素を代表にする
    LitSurface surface = (LitSurface)0;
    uint2 pixel = uint2(0u, 0u);
    uint pixelOffset = 0u;
    bool lit = false;
    if (inside)
    {
        const uint firstOffset = FirstSampleOffset(samplePixel);
        const uint pixelCount = gSampleScale * gSampleScale;
        for (uint i = 0u; i < pixelCount && !lit; ++i)
        {
            pixelOffset = (firstOffset + i) % pixelCount;
            pixel = SampleToScreenPixel(samplePixel, pixelOffset);
            lit = all(pixel < uint2(gWidth, gHeight)) && LoadLitSurface(pixel, surface);
        }
    }

    // 本数ぶんの乱数は、[0,1) を等分した所へ 1 つずつ置く
    const float noise = ManyLightsNoise(samplePixel, kManyLightsSelectSequence).x;
    const float2 hiddenNoise = ManyLightsNoise(samplePixel, kManyLightsHiddenSequence);
    const float strata = 1.0f / float(gSampleCount);
    const bool drawsMore = gSampleCount > 4u;
    Lottery lottery = BeginLottery(frac(noise + strata * float4(0.0f, 1.0f, 2.0f, 3.0f)));
    Lottery lotteryMore = BeginLottery(frac(noise + strata * float4(4.0f, 5.0f, 6.0f, 7.0f)));
    HiddenLottery hidden = { 0u, 0.0f, 0.0f, hiddenNoise.x };
    // 光が届いたライトの、初めの 8 灯
    uint4 firstTickets = 0u.xxxx;
    uint4 firstTicketsMore = 0u.xxxx;
    uint lightCount = 0u;
    float weightSum = 0.0f;
    float movedWeight = 0.0f; // weightSum のうち、動いたライトの分
    LightRadiance total = (LightRadiance)0; // 光が届いたライトの、影が無いときの明るさの合計
    if (lit)
    {
        LightGridCursor cursor = BeginScreenLightGrid(gLightGridCells, gLightCounts, surface.position);
        uint listIndex;
        [loop]
        while (NextGridLight(gLightGridCells, cursor, listIndex))
        {
            const uint lightRow = gLightGridList[listIndex];
            const LocalLight light = gLocalLights[lightRow];
            LocalLightSample arrived;
            if (!SampleLocalLight(light, surface.position, kLocalLightMinDistance, arrived))
            {
                continue;
            }
            const LightRadiance radiance = ShadeLocalLight(surface, light, arrived);
            const float weight = LightRadianceWeight(surface, radiance);
            if (!(weight > kMinLightWeight))
            {
                continue;
            }
            const bool castsShadow = (light.flags & kLocalLightCastsShadow) != 0u;
            const bool hasSize = LocalLightType(light) == kLightTypeArea || light.sourceRadius > 0.0f;
            const uint ticket = listIndex | (castsShadow ? kTicketCastsShadow : 0u) | (hasSize ? kTicketHasSize : 0u);
            if (castsShadow && !WasVisible(lightRow))
            {
                AddToHiddenLottery(hidden, ticket, weight);
                continue;
            }
            firstTickets = select(lightCount.xxxx == uint4(0u, 1u, 2u, 3u), ticket.xxxx, firstTickets);
            weightSum += weight;
            movedWeight += (light.flags & kLocalLightMoved) != 0u ? weight : 0.0f;
            AddToLottery(lottery, ticket, weight, weightSum);
            if (drawsMore)
            {
                firstTicketsMore = select(lightCount.xxxx == uint4(4u, 5u, 6u, 7u), ticket.xxxx, firstTicketsMore);
                AddToLottery(lotteryMore, ticket, weight, weightSum);
            }
            total.diffuse += radiance.diffuse;
            total.specular += radiance.specular;
            ++lightCount;
        }
    }

    // 届かなかったライトのくじを引くか（明るさの割合に合わせる。上限あり）
    const float hiddenShare = hidden.weightSum > 0.0f
        ? min(hidden.weightSum / (hidden.weightSum + weightSum), kHiddenShare) : 0.0f;
    const float hiddenChance = lightCount == 0u ? (hidden.weightSum > 0.0f ? 1.0f : 0.0f)
        : min(hiddenShare * float(gSampleCount), gSampleCount == 1u ? 0.5f : 1.0f);
    const bool drawsHidden = hiddenChance > 0.0f && hiddenNoise.y < hiddenChance;
    const uint visibleCount = gSampleCount - (drawsHidden ? 1u : 0u);
    // 1 本しか引かないときは、どちらか片方のくじだけになる分を割り戻す
    const float singleScale = gSampleCount == 1u ? 1.0f / max(1.0f - hiddenChance, 0.5f) : 1.0f;

    // 選んだ結果を並べる（最後の 1 本を、届かなかったライトのくじに使う）
    uint tickets[kManyLightsMaxSamples];
    float weights[kManyLightsMaxSamples];
    uint shares[kManyLightsMaxSamples];
    const bool takesAll = lightCount <= visibleCount;
    const float lotteryScale = weightSum / float(max(visibleCount, 1u));
    uint k;
    [unroll]
    for (k = 0u; k < 4u; ++k)
    {
        tickets[k] = takesAll ? firstTickets[k] : lottery.ticket[k];
        weights[k] = takesAll ? (k < lightCount ? singleScale : 0.0f)
            : singleScale * lotteryScale / max(lottery.weight[k], kMinLightWeight);
        tickets[k + 4u] = takesAll ? firstTicketsMore[k] : lotteryMore.ticket[k];
        weights[k + 4u] = takesAll ? (k + 4u < lightCount ? singleScale : 0.0f)
            : singleScale * lotteryScale / max(lotteryMore.weight[k], kMinLightWeight);
        shares[k] = 1u;
        shares[k + 4u] = 1u;
    }
    if (!takesAll)
    {
        // 光る面に大きさの無いライトは、何本引いても同じ影になるので 1 本にまとめる
        for (k = 1u; k < visibleCount; ++k)
        {
            for (uint j = 0u; j < k; ++j)
            {
                if (tickets[j] == tickets[k] && weights[j] > 0.0f && (tickets[k] & kTicketHasSize) == 0u)
                {
                    weights[j] += weights[k];
                    ++shares[j];
                    weights[k] = 0.0f;
                    break;
                }
            }
        }
    }

    // くじの当たり外れを打ち消す分。前のフレームで光が届いた割合だけ効かせる
    if (inside)
    {
        float4 diffuseRest = 0.0f.xxxx;
        float4 specularRest = 0.0f.xxxx;
        const bool exact = takesAll && gSampleCount > 1u;
        if (lit && !exact && weightSum > 0.0f && gLightHistoryValid != 0u)
        {
            const float2 previous = PreviousPixel(pixel, gGBufferMotion.Load(int3(pixel, 0)).xy) + 0.5f;
            if (all(previous >= 0.0f) && all(previous < float2(gWidth, gHeight)))
            {
                const float share = gVisibleShare.Load(int3(int2(previous) / int(gSampleScale), 0));
                LightRadiance rest = LotteryRest(surface, total, tickets, weights, visibleCount);
                rest.diffuse *= share;
                rest.specular *= share
                    * smoothstep(kSpecularRestRoughness.x, kSpecularRestRoughness.y, surface.roughness);
                EncodeManyLights(surface, rest, diffuseRest, specularRest);
            }
        }
        gDiffuseRest[samplePixel] = float4(diffuseRest.rgb, movedWeight / max(weightSum, kMinLightWeight));
        gSpecularRest[samplePixel] = specularRest;
    }

    if (drawsHidden)
    {
        // また届くようになった 1 本が、まわりから浮いて光らないように、重みは全部のライトの合計までにする
        tickets[visibleCount] = hidden.ticket;
        weights[visibleCount] = min(hidden.weightSum / hiddenChance, hidden.weightSum + weightSum) / hidden.weight;
        shares[visibleCount] = 1u;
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
            sample.fromHidden = drawsHidden && k == visibleCount;
            sample.shares = shares[k];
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
