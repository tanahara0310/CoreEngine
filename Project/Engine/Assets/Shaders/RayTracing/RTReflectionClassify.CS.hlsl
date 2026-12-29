// ============================================================
// 物の映り込み：画素を仕分けて、撃つ画素の一覧と、映り込みのある升の一覧を作る
// 粗い面では、同じ面が続く 2x2 画素に 1 本だけ撃つ（撃つ画素はフレームごとに巡る）。
// ざらつき取りを DLSS に任せるときは、粗い面の画素が決まった確率で撃つ（撃った画素はその分明るくする）。
// 映り込みの無い升には「撃っていない」を書いて、後の段が飛ばせるようにする。
// ============================================================

#include "../Include/Common/Sampling.hlsli"
#include "../Include/RayTracing/RTReflectionCommon.hlsli"

Texture2D<float> gSceneDepth : register(t0);
Texture2D<float4> gNormalRoughness : register(t1);
RWTexture2D<float4> gReflectionTrace : register(u0);
RWTexture2D<float4> gResolvedOutput : register(u1);
RWTexture2D<float4> gHistoryOutput : register(u2);
RWTexture2D<float4> gHistoryGuideOutput : register(u3);
RWTexture2D<float4> gReflectionOutput : register(u4);
RWStructuredBuffer<uint> gReflectionRays : register(u5);   // [1] から後ろ = 撃つ画素
RWStructuredBuffer<uint> gReflectionTiles : register(u6);  // [1] から後ろ = 映り込みのある升
RWStructuredBuffer<uint> gReflectionCounts : register(u7); // [0] = 撃つ画素の数 / [1] = 升の数
RWStructuredBuffer<uint> gEmptyTileAges : register(u8);    // 升ごとの、空になってから書き直した回数

/// @brief 同じ面とみなす、面の高さの差（カメラからの距離に対する割合）
static const float kPlaneTolerance = 0.003f;
/// @brief 同じ面とみなす、法線どうしの内積の下限
static const float kNormalTolerance = 0.95f;
/// @brief 同じ面とみなす、粗さの差
static const float kRoughnessTolerance = 0.05f;
/// @brief 撃つ向きの乱数と重ならないようにする、列の番号の印
static const uint kThinningSequence = 0x27d4eb2du;
/// @brief 空になった升を書き直す回数（交互に使う 2 枚の履歴を両方消す）
static const uint kEmptyTileWrites = 2u;

groupshared uint gsHasReflection;

/// @brief 画素に写っている面
struct PixelSurface
{
    float3 position;
    float3 normal;
    float roughness;
    bool reflects; // 物の映り込みのある面か
};

PixelSurface LoadPixelSurface(uint2 pixel)
{
    PixelSurface surface;
    surface.position = float3(0.0f, 0.0f, 0.0f);
    surface.normal = float3(0.0f, 1.0f, 0.0f);
    surface.roughness = 0.0f;
    surface.reflects = false;
    if (any(pixel >= uint2(gWidth, gHeight)))
    {
        return surface;
    }
    // 背景・ライティングしない材質（粗さ 0 の印）・粗さの上限以上の面には映さない
    const float4 normalRoughness = gNormalRoughness.Load(int3(pixel, 0));
    surface.roughness = saturate(normalRoughness.a);
    if (surface.roughness == 0.0f || surface.roughness >= gMaxRoughness || ReflectionWeight(surface.roughness) <= 0.0f)
    {
        return surface;
    }
    const float ndcDepth = gSceneDepth.Load(int3(pixel, 0));
    if (IsBackgroundDepth(ndcDepth))
    {
        return surface;
    }
    surface.position = PositionOnRay(pixel, ndcDepth);
    surface.normal = DecodeGBufferNormal(normalRoughness);
    surface.reflects = !IsUnderwater(surface.position);
    return surface;
}

/// @brief 2x2 の代表の画素のレイを使ってよいか（粗い面で、代表と同じ面の上にある）
bool CanShareRay(uint2 pixel, PixelSurface surface)
{
    const uint2 rayPixel = SharedRayPixel(pixel);
    if (surface.roughness < gHalfRateRoughness || all(rayPixel == pixel))
    {
        return false;
    }
    const PixelSurface other = LoadPixelSurface(rayPixel);
    return other.reflects && other.roughness >= gHalfRateRoughness
        && abs(other.roughness - surface.roughness) <= kRoughnessTolerance
        && dot(other.normal, surface.normal) >= kNormalTolerance
        && abs(dot(other.position - surface.position, surface.normal))
            <= kPlaneTolerance * length(gViewPosition - surface.position);
}

[numthreads(8, 8, 1)]
void main(uint3 groupId : SV_GroupID, uint groupIndex : SV_GroupIndex, uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchThreadId.xy;
    const PixelSurface surface = LoadPixelSurface(pixel);
    const bool shares = surface.reflects && CanShareRay(pixel, surface);
    const bool skips = surface.reflects
        && UintToUnitFloat(WhiteNoiseFixed(pixel, gFrameIndex ^ kThinningSequence).x) >= ReflectionKeepRate(surface.roughness);
    const bool shoots = surface.reflects && !shares && !skips;

    // 撃つ画素を一覧へ詰める
    const uint rayCount = WaveActiveCountBits(shoots);
    if (rayCount > 0)
    {
        uint first = 0;
        if (WaveIsFirstLane())
        {
            InterlockedAdd(gReflectionCounts[0], rayCount, first);
        }
        first = WaveReadLaneFirst(first);
        const uint slot = first + WavePrefixCountBits(shoots);
        if (shoots)
        {
            gReflectionRays[1 + slot] = PackPixel(pixel);
        }
    }

    // 升の中に映り込みのある画素があるか
    if (groupIndex == 0)
    {
        gsHasReflection = 0;
    }
    GroupMemoryBarrierWithGroupSync();
    if (surface.reflects)
    {
        InterlockedOr(gsHasReflection, 1u);
    }
    GroupMemoryBarrierWithGroupSync();

    const uint tileIndex = groupId.y * gTileCountX + groupId.x;
    const uint age = gHistoryValid != 0 ? gEmptyTileAges[tileIndex] : 0u;
    const bool hasReflection = gsHasReflection != 0;
    AllMemoryBarrierWithGroupSync();
    if (groupIndex == 0)
    {
        gEmptyTileAges[tileIndex] = hasReflection ? 0u : min(age + 1u, kEmptyTileWrites);
        if (hasReflection)
        {
            uint slot = 0;
            InterlockedAdd(gReflectionCounts[1], 1u, slot);
            gReflectionTiles[1 + slot] = PackPixel(groupId.xy);
        }
    }

    if (any(pixel >= uint2(gWidth, gHeight)))
    {
        return;
    }
    if (hasReflection)
    {
        // 撃つ画素の値は、撃つ段が書く
        if (!shoots)
        {
            // 確率で外れた画素は、光が届かなかったレイとして扱う
            gReflectionTrace[pixel] =
                float4(0.0f, 0.0f, 0.0f, skips ? 0.0f : (shares ? kSharedReflectionRay : kNoReflectionRay));
        }
    }
    else if (age < kEmptyTileWrites)
    {
        gReflectionTrace[pixel] = float4(0.0f, 0.0f, 0.0f, kNoReflectionRay);
        gResolvedOutput[pixel] = float4(0.0f, 0.0f, 0.0f, kNoReflectionRay);
        gHistoryOutput[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        gHistoryGuideOutput[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        gReflectionOutput[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
}
