// ============================================================
// 大量のライトの照明：霧・半透明の物・粒が読む、影の格子を作る
// 升ごとに、升の中の 1 点に届くライトをくじで選び、そのライトへ影のレイを撃って、
// 影のある光と影の無い光を、前のフレームの同じ場所の分と混ぜる（読み方は LightShadowVolume.hlsli）。
// 選ばれやすさは、影が無いときの明るさに比例する。届くライトが選ぶ数以下なら、全部を選ぶ。
// 書く値は、升に届く明るさの合計で割ってそろえる（読む側が使うのは 2 つの比だけなので、明るさは要らない）。
// 物の面より奥の升には 0 を書く（比を平均するときの重みが 0 になる）。
// ============================================================

#include "../Include/Common/DepthReconstruction.hlsli"
#include "../Include/Common/Sampling.hlsli"
#include "../Include/Lighting/LightGrid.hlsli"
#include "../Include/Lighting/LightShadowVolume.hlsli"
#include "../Include/RayTracing/RTTrace.hlsli"
#include "ManyLightsLightPoint.hlsli"
#include "ManyLightsLottery.hlsli"

// CPU 側 Graphics/RayTracing/ManyLights/ManyLightsVolume.cpp の ManyLightsVolumeConstants と一致させること
cbuffer ManyLightsVolumeConstants : register(b0)
{
    float4x4 gPrevViewProj;      // 前のフレームの View * Projection（ジッタ無し）
    float4 gPrevViewZ;           // dot(float4(ワールドの位置, 1), gPrevViewZ) = 前のフレームのカメラからの奥行き [m]
    float3 gViewPosition;        // カメラの位置
    uint gWidth;                 // 画面の幅
    float3 gRayOrigin;           // 左上の画素を通る視線（奥行き 1m まで。ジッタ無し）
    uint gHeight;                // 画面の高さ
    float3 gRayStepX;            // 右へ 1 画素進んだときの視線の変わり方
    uint gFrameIndex;            // 乱数の列の番号
    float3 gRayStepY;            // 下へ 1 画素進んだときの視線の変わり方
    uint gRaysPerCell;           // 升 1 つが選ぶライトの数（1〜4）
    float2 gProjectionZW;        // 深度をカメラからの奥行きへ直す値（proj._33, proj._43）
    float gHistoryWeight;        // 前のフレームの分を混ぜる割合（0 = 混ぜない）
    float gMaxRayDistance;       // 影のレイの長さの上限 [m]
    uint gHitInstanceTableIndex; // 材質のインスタンス表（アルファで抜ける所を調べる）
    uint gHitSubMeshTableIndex;  // 材質のサブメッシュ表
    uint gCellPixels;            // 升 1 つの画面の 1 辺 [画素]
    float gPad0_;
};

ConstantBuffer<LightCounts> gLightCounts : register(b1);
RaytracingAccelerationStructure gScene : register(t0);
Texture2D<float> gSceneDepth : register(t1);
StructuredBuffer<LocalLight> gLocalLights : register(t2);
StructuredBuffer<uint> gLightGridList : register(t3);
StructuredBuffer<uint> gLightGridCells : register(t4);
StructuredBuffer<uint> gLightProfiles : register(t5);
Texture3D<float4> gHistory : register(t6); // 前のフレームの影の格子
SamplerState gSampler : register(s0);
RWTexture3D<float4> gVolume : register(u0);

// 乱数の使い道ごとの、列の番号の印
static const uint kPositionSequence = 0x9e3779b9u;
static const uint kLotterySequence = 0x85ebca6bu;
static const uint kLightPointSequence = 0xc2b2ae35u;

/// @brief 点を面から離す、カメラからの奥行きの割合
static const float kSurfaceMargin = 0.002f;
/// @brief 点を面から離す距離の下限 [m]
static const float kMinSurfaceMargin = 0.01f;
/// @brief 光の全部が動いているライトから来る升で、前のフレームの分を混ぜる割合に掛ける値
static const float kMovedHistoryScale = 0.6f;

/// @brief 升の 1 段ずつの値
struct CellLight
{
    float4 layers[kLightShadowVolumeLayers];
};

/// @brief 画素を通る視線（奥行き 1m まで）
float3 ViewRay(float2 pixel)
{
    return gRayOrigin + gRayStepX * pixel.x + gRayStepY * pixel.y;
}

float2 CellNoise(uint3 cell, uint sequence)
{
    return SpatioTemporalNoise(cell.xy, gFrameIndex, sequence + cell.z * 4099u);
}

/// @brief 点から、ライトの光る面の上の 1 点までの間に、光をさえぎる物が無いか
bool IsLightVisible(float3 position, LocalLight light, float2 random, float pixelFootprint)
{
    const float3 toTarget = SampleLightPoint(light, position, random) - position;
    const float targetDistance = length(toTarget);
    RayDesc ray;
    ray.Origin = position;
    ray.Direction = toTarget / max(targetDistance, 1.0e-4f);
    ray.TMin = 0.001f;
    ray.TMax = max(min(targetDistance - LocalLightShadowStart(light), gMaxRayDistance), ray.TMin);
    const RTSceneTables tables = MakeRTSceneTables(gHitInstanceTableIndex, gHitSubMeshTableIndex);
    return !TraceRTOcclusion(gScene, tables, ray, kRTInstanceMaskShadowCaster, pixelFootprint, 0.0f);
}

/// @brief 点に届く光を、くじで選んだライトの分だけ足す
/// @param minDistance 逆二乗に使う距離の下限 [m]
/// @param movedShare 光のうち、動いたライトの割合
CellLight GatherLight(uint3 cell, float3 position, float minDistance, float pixelFootprint, float random,
    out float movedShare)
{
    CellLight result = (CellLight)0;
    movedShare = 0.0f;

    const uint count = clamp(gRaysPerCell, 1u, 4u);
    Lottery lottery = BeginLottery(frac(random + float4(0.0f, 1.0f, 2.0f, 3.0f) / float(count)));
    uint4 firstTickets = 0u.xxxx;
    uint lightCount = 0u;
    float weightSum = 0.0f;
    float movedWeight = 0.0f;
    LightGridCursor cursor = BeginScreenLightGrid(gLightGridCells, gLightCounts, position);
    uint listIndex;
    [loop]
    while (NextGridLight(gLightGridCells, cursor, listIndex))
    {
        const LocalLight light = gLocalLights[gLightGridList[listIndex]];
        LocalLightSample arrived;
        if (!SampleLocalLight(light, gLightProfiles, position, minDistance, arrived))
        {
            continue;
        }
        const float weight = dot(light.color, 1.0f / 3.0f) * arrived.attenuation;
        if (!(weight > 0.0f))
        {
            continue;
        }
        firstTickets = select(lightCount.xxxx == uint4(0u, 1u, 2u, 3u), listIndex.xxxx, firstTickets);
        weightSum += weight;
        movedWeight += (light.flags & kLocalLightMoved) != 0u ? weight : 0.0f;
        AddToLottery(lottery, listIndex, weight, weightSum);
        ++lightCount;
    }
    if (lightCount == 0u)
    {
        return result;
    }
    movedShare = movedWeight / weightSum;

    const bool takesAll = lightCount <= count;
    const uint drawCount = takesAll ? lightCount : count;
    [loop]
    for (uint k = 0u; k < drawCount; ++k)
    {
        const LocalLight light = gLocalLights[gLightGridList[takesAll ? firstTickets[k] : lottery.ticket[k]]];
        LocalLightSample arrived;
        if (!SampleLocalLight(light, gLightProfiles, position, minDistance, arrived))
        {
            continue;
        }
        // 明るさの合計で割った、このライトの分（くじで選んだときは、選ばれやすさでも割る）
        const float3 color = light.color * (arrived.attenuation
            / (takesAll ? weightSum : float(count) * max(lottery.weight[k], 1.0e-30f)));
        const bool visible = (light.flags & kLocalLightCastsShadow) == 0u
            || IsLightVisible(position, light, CellNoise(cell, kLightPointSequence + k * 7919u), pixelFootprint);
        const float4 moments = float4(1.0f, arrived.direction);
        [unroll]
        for (uint i = 0u; i < 3u; ++i)
        {
            result.layers[i] += visible ? moments * color[i] : 0.0f.xxxx;
            result.layers[i + 3u] += moments * color[i];
        }
    }
    return result;
}

/// @brief 升の中心を前のフレームの格子へ写した、画像を引く位置
/// @return 前のフレームの格子の外なら false
bool PreviousPosition(uint3 cell, out float3 position)
{
    position = float3(0.0f, 0.0f, 0.0f);
    const float viewZ = LightShadowVolumeSliceToDepth(gLightCounts, float(cell.z) + 0.5f);
    const float3 center = gViewPosition + ViewRay((float2(cell.xy) + 0.5f) * float(gCellPixels) - 0.5f) * viewZ;
    const float4 clip = mul(float4(center, 1.0f), gPrevViewProj);
    if (clip.w <= 1.0e-4f)
    {
        return false;
    }
    const float2 ndc = clip.xy / clip.w;
    const float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
    const float depthRatio = LightShadowVolumeDepthToRatio(gLightCounts, dot(float4(center, 1.0f), gPrevViewZ));
    // 右と下の端の升は、中心が画面の外に出ることがある
    if (any(uv < 0.0f) || any(uv * gLightCounts.shadowVolumeUvScale > 1.0f) || depthRatio > 1.0f)
    {
        return false;
    }
    position = LightShadowVolumePosition(gLightCounts, uv, depthRatio);
    return true;
}

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    const uint3 size = gLightCounts.shadowVolumeSize;
    if (any(cell >= size))
    {
        return;
    }

    // 升の中の点（物の面があるときは、面より手前だけから選ぶ）
    const float2 pixelNoise = CellNoise(cell, kPositionSequence);
    const float2 depthNoise = CellNoise(cell, kLotterySequence);
    const uint2 pixel = min(uint2((float2(cell.xy) + pixelNoise) * float(gCellPixels)), uint2(gWidth, gHeight) - 1u);
    const float nearZ = LightShadowVolumeSliceToDepth(gLightCounts, float(cell.z));
    const float farZ = LightShadowVolumeSliceToDepth(gLightCounts, float(cell.z) + 1.0f);
    float lastZ = farZ;
    const float ndcDepth = gSceneDepth.Load(int3(pixel, 0));
    if (!IsBackgroundDepth(ndcDepth))
    {
        const float surfaceZ = LinearizeViewDepth(ndcDepth, gProjectionZW);
        lastZ = min(lastZ, surfaceZ - max(surfaceZ * kSurfaceMargin, kMinSurfaceMargin));
    }

    CellLight light = (CellLight)0;
    float movedShare = 0.0f;
    if (lastZ > nearZ)
    {
        const float viewZ = lerp(nearZ, lastZ, depthNoise.x);
        const float3 position = gViewPosition + ViewRay(float2(pixel)) * viewZ;
        const float pixelFootprint = viewZ * length(gRayStepX);
        const float cellRadius = 0.5f * length(float3((pixelFootprint * float(gCellPixels)).xx, farZ - nearZ));
        light = GatherLight(cell, position, max(cellRadius, kLocalLightMinDistance), pixelFootprint, depthNoise.y, movedShare);
    }

    float historyWeight = gHistoryWeight * lerp(1.0f, kMovedHistoryScale, movedShare);
    float3 previous;
    if (gHistoryWeight <= 0.0f || !PreviousPosition(cell, previous))
    {
        historyWeight = 0.0f;
    }
    [unroll]
    for (uint i = 0u; i < kLightShadowVolumeLayers; ++i)
    {
        float4 value = light.layers[i];
        if (historyWeight > 0.0f)
        {
            value = lerp(value, SampleLightShadowLayer(gHistory, gSampler, gLightCounts, previous, i), historyWeight);
        }
        gVolume[uint3(cell.xy, cell.z + i * size.z)] = value;
    }
}
