// ============================================================
// デカール：画面を 16x16 画素の升に分け、升ごとに届くデカールの印を付ける
// 1 グループが 8x8 個の升（128x128 画素）を受け持つ。先にグループ全体へ届く物を選び、
// その中から升ごとに選ぶ。届く物がある升だけを一覧へ詰め、貼る計算の起動の引数を書く。
// ============================================================

#include "../Include/Common/DepthReconstruction.hlsli"
#include "../Include/Decal/DecalCommon.hlsli"

Texture2D<float> gSceneDepth : register(t0);
StructuredBuffer<DecalInstance> gDecals : register(t1);
RWStructuredBuffer<uint2> gDecalTiles : register(u0);    // x = 升の位置（下位 16 ビットが横）/ y = 印のある語
RWStructuredBuffer<uint> gDecalTileMasks : register(u1); // 升ごとに kDecalMaskWords 語
RWStructuredBuffer<uint> gDecalArguments : register(u2); // [0..2] = 起動するグループの数 / [3] = 升の数

SamplerState gDepthSampler : register(s0);

/// @brief グループの 1 辺の升の数
static const uint kTilesPerGroupSide = 8;
static const uint kTilesPerGroup = kTilesPerGroupSide * kTilesPerGroupSide;
/// @brief 箱の端の判定に足す余裕（箱の大きさに対する割合）
static const float kBoxMargin = 1.0e-3f;
/// @brief 面が 1 つも無いときの、奥行きの範囲
static const uint kEmptyNear = 0x7f7fffffu;
static const uint kEmptyFar = 0u;

groupshared uint gsNear; // グループの中の、いちばん手前の面の奥行き（正の float のビットの並びは大小の順が同じ）
groupshared uint gsFar;
groupshared uint gsCandidates[kDecalMaskWords];

/// @brief 升に写っている面が入っている、視線の束
struct TileVolume
{
    float3 centerRay; // 升の中心を通る視線（奥行き 1m まで）
    float2 halfSize;  // 中心から端までの画素数
    float2 depth;     // 面の奥行きの範囲
};

/// @brief 升に写っている面の奥行きの範囲（面が無ければ x が y より大きい）
float2 LoadTileDepthRange(uint2 tile)
{
    float nearest = 1.0f;
    float farthest = 0.0f;
    const float2 texelSize = 1.0f / float2(gWidth, gHeight);
    for (uint i = 0; i < kDecalTileSize * kDecalTileSize / 4; ++i)
    {
        // 2x2 画素の真ん中を引いて、4 画素分をまとめて読む
        const uint2 corner = tile * kDecalTileSize + 2 * uint2(i % (kDecalTileSize / 2), i / (kDecalTileSize / 2));
        const float4 depths = gSceneDepth.GatherRed(gDepthSampler, (float2(corner) + 1.0f) * texelSize);
        [unroll]
        for (uint c = 0; c < 4; ++c)
        {
            if (!IsBackgroundDepth(depths[c]))
            {
                nearest = min(nearest, depths[c]);
                farthest = max(farthest, depths[c]);
            }
        }
    }
    if (farthest < nearest)
    {
        return float2(asfloat(kEmptyNear), 0.0f);
    }
    return float2(LinearizeViewDepth(nearest, gProjectionZW), LinearizeViewDepth(farthest, gProjectionZW));
}

/// @brief firstPixel から size 画素の四角を通る、視線の束
TileVolume MakeVolume(uint2 firstPixel, uint size, float2 depth)
{
    TileVolume volume;
    volume.halfSize = 0.5f * (float)size;
    const float2 center = float2(firstPixel) + volume.halfSize - 0.5f;
    volume.centerRay = gRayOrigin + center.x * gRayStepX + center.y * gRayStepY;
    volume.depth = depth;
    return volume;
}

/// @brief 視線の束が、デカールの箱に触れていそうか（箱の 3 つの向きで、離れていないかを調べる）
bool TouchesDecal(TileVolume volume, uint index)
{
    const float3x3 toBox = float3x3(gDecals[index].boxX, gDecals[index].boxY, gDecals[index].boxZ);
    const float3 offset = float3(gDecals[index].boxOffsetX, gDecals[index].boxOffsetY, gDecals[index].boxOffsetZ);
    const float3 center = mul(toBox, volume.centerRay);
    const float3 extent = abs(mul(toBox, gRayStepX)) * volume.halfSize.x + abs(mul(toBox, gRayStepY)) * volume.halfSize.y;
    const float3 low = min((center - extent) * volume.depth.x, (center - extent) * volume.depth.y) + offset;
    const float3 high = max((center + extent) * volume.depth.x, (center + extent) * volume.depth.y) + offset;
    return all(low <= 0.5f + kBoxMargin) && all(high >= -0.5f - kBoxMargin);
}

[numthreads(kTilesPerGroupSide, kTilesPerGroupSide, 1)]
void main(uint3 groupId : SV_GroupID, uint groupIndex : SV_GroupIndex, uint3 dispatchThreadId : SV_DispatchThreadID)
{
    if (groupIndex == 0)
    {
        gsNear = kEmptyNear;
        gsFar = kEmptyFar;
    }
    if (groupIndex < kDecalMaskWords)
    {
        gsCandidates[groupIndex] = 0;
    }
    GroupMemoryBarrierWithGroupSync();

    // 升とグループの、面の奥行きの範囲
    const uint2 tile = dispatchThreadId.xy;
    const bool isInside = all(tile * kDecalTileSize < uint2(gWidth, gHeight));
    float2 depth = float2(asfloat(kEmptyNear), 0.0f);
    if (isInside)
    {
        depth = LoadTileDepthRange(tile);
    }
    const bool hasSurface = depth.x <= depth.y;
    if (hasSurface)
    {
        InterlockedMin(gsNear, asuint(depth.x));
        InterlockedMax(gsFar, asuint(depth.y));
    }
    GroupMemoryBarrierWithGroupSync();

    // グループ全体へ届く物を、スレッドで手分けして選ぶ
    if (gsNear <= gsFar)
    {
        const uint groupPixels = kDecalTileSize * kTilesPerGroupSide;
        const TileVolume volume = MakeVolume(groupId.xy * groupPixels, groupPixels, asfloat(uint2(gsNear, gsFar)));
        for (uint i = groupIndex; i < gDecalCount; i += kTilesPerGroup)
        {
            if (TouchesDecal(volume, i))
            {
                InterlockedOr(gsCandidates[i / 32], 1u << (i % 32));
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();

    if (!hasSurface)
    {
        return;
    }

    // その中から、升へ届く物を選ぶ
    const TileVolume volume = MakeVolume(tile * kDecalTileSize, kDecalTileSize, depth);
    uint masks[kDecalMaskWords];
    uint usedWords = 0;
    const uint wordCount = (gDecalCount + 31) / 32;
    for (uint word = 0; word < wordCount; ++word)
    {
        masks[word] = 0;
        for (uint bits = gsCandidates[word]; bits != 0; bits &= bits - 1)
        {
            const uint bit = firstbitlow(bits);
            if (TouchesDecal(volume, word * 32 + bit))
            {
                masks[word] |= 1u << bit;
            }
        }
        if (masks[word] != 0)
        {
            usedWords |= 1u << word;
        }
    }
    if (usedWords == 0)
    {
        return;
    }

    uint slot = 0;
    InterlockedAdd(gDecalArguments[kDecalTileCountIndex], 1, slot);
    InterlockedMax(gDecalArguments[1], slot / kDecalTilesPerRow + 1);
    gDecalTiles[slot] = uint2(tile.x | (tile.y << 16), usedWords);
    for (uint used = usedWords; used != 0; used &= used - 1)
    {
        const uint usedWord = firstbitlow(used);
        gDecalTileMasks[slot * kDecalMaskWords + usedWord] = masks[usedWord];
    }
}
