// ============================================================
// 動く光の照り返し（DDGI）：このフレームに撃ったレイの結果を、点の画像へ少しずつ混ぜる
// 1 グループ = 1 点・1 スレッド = 点の画像の 1 画素（縁を含む）。
// 内側の画素はレイの結果を向きで重み付けして平均し、前の値と混ぜる。距離の画素に効くレイは、
// フレームに 1 回作った表（DDGIDistanceWeights.CS.hlsl）で引く。縁の画素は内側の画素を写す
// （読むときの補間が、八面体の折り返しの向こう側とつながるように）。
// 使わない点（DDGIProbeState.CS.hlsl が決める）は混ぜない（測る段もレイを撃たない）。
// DDGI_BLEND_DISTANCE が 0 なら照り返し、1 なら距離（平均と二乗の平均）を混ぜる。
// ============================================================

#include "../../Include/Lighting/DDGICommon.hlsli"

#if DDGI_BLEND_DISTANCE
static const uint kTexels = kDDGIDistanceTexels;
#else
static const uint kTexels = kDDGIIrradianceTexels;
#endif

cbuffer DDGIUpdateConstants : register(b0)
{
    float4x4 gRayRotation;   // このフレームのレイの向きの回し方
    uint gUpdateStart;       // このフレームに測る最初の点の通し番号
    uint gUpdateCount;       // このフレームに測る点の数
    uint gTotalProbeCount;   // 全段の点の数
    float gHysteresis;       // 前の値を残す割合
    float gMaxRayDistance;   // レイの長さ [m]
    float gBackfaceRatio;    // 裏に当たったレイがこの割合を超えた点は照り返しを測り直さない
    float gSkyMip;           // 空へ抜けたレイが読む空のキューブマップのミップ
    uint gPad0_;
};

ConstantBuffer<DDGIVolume> gDDGIVolume : register(b1);

Texture2D<float4> gDDGIRayData : register(t0);
#if DDGI_BLEND_DISTANCE
Texture2D<float2> gDDGIDistanceWeights : register(t1);
RWTexture2D<float2> gDDGIOutput : register(u0);
#else
RWTexture2D<float4> gDDGIOutput : register(u0);
#endif
RWTexture2D<float4> gDDGIProbeData : register(u1);

#if DDGI_BLEND_DISTANCE
groupshared float sRayDistances[kDDGIMaxRaysPerProbe];
#else
// 共有メモリは 4 成分ずつ 1 回で読めるように並べる（xyz = 向き）
groupshared float4 sRayDirections[kDDGIMaxRaysPerProbe];
groupshared float4 sRays[kDDGIMaxRaysPerProbe];
#endif
groupshared float4 sTile[kTexels * kTexels];
groupshared uint sBackfaces;

#if !DDGI_BLEND_DISTANCE
/// @brief 4 本のレイの明るさを、画素の向きとの cos で重みを付けて足す（裏に当たったレイは数えない）
void AccumulateIrradiance4(float3 texelDirection, uint first, inout float3 sum, inout float weightSum)
{
    const float4 ray0 = sRays[first + 0];
    const float4 ray1 = sRays[first + 1];
    const float4 ray2 = sRays[first + 2];
    const float4 ray3 = sRays[first + 3];
    const float4 weight = saturate(float4(
        dot(texelDirection, sRayDirections[first + 0].xyz), dot(texelDirection, sRayDirections[first + 1].xyz),
        dot(texelDirection, sRayDirections[first + 2].xyz), dot(texelDirection, sRayDirections[first + 3].xyz)))
        * float4(float4(ray0.a, ray1.a, ray2.a, ray3.a) >= 0.0f);
    sum += weight.x * ray0.rgb + weight.y * ray1.rgb + weight.z * ray2.rgb + weight.w * ray3.rgb;
    weightSum += dot(weight, 1.0f);
}

/// @brief 1 本のレイの明るさを、画素の向きとの cos で重みを付けて足す（裏に当たったレイは数えない）
void AccumulateIrradiance1(float3 texelDirection, uint index, inout float3 sum, inout float weightSum)
{
    const float4 ray = sRays[index];
    const float weight = saturate(dot(texelDirection, sRayDirections[index].xyz)) * float(ray.a >= 0.0f);
    sum += weight * ray.rgb;
    weightSum += weight;
}
#endif

[numthreads(kTexels, kTexels, 1)]
void main(uint3 groupId : SV_GroupID, uint3 groupThreadId : SV_GroupThreadID, uint groupIndex : SV_GroupIndex)
{
    const uint slot = groupId.x;
    const uint rayCount = min(gDDGIVolume.raysPerProbe, kDDGIMaxRaysPerProbe);

    uint cascade;
    uint3 storage;
    DDGIProbeFromIndex(gDDGIVolume, (gUpdateStart + slot) % gTotalProbeCount, cascade, storage);
    const uint2 atlasCoord = DDGIProbeAtlasCoord(gDDGIVolume, cascade, storage);
    const float4 probeData = gDDGIProbeData[atlasCoord];
    if (!DDGIProbeIsActive(probeData))
    {
        return;
    }

    if (groupIndex == 0)
    {
        sBackfaces = 0;
    }
    GroupMemoryBarrierWithGroupSync();

    // レイの結果と向きは点ごとに 1 回だけ読んで共有し、裏に当たった本数も数える
    uint backfaces = 0;
    for (uint r = groupIndex; r < rayCount; r += kTexels * kTexels)
    {
        const float4 ray = gDDGIRayData.Load(int3(r, slot, 0));
#if DDGI_BLEND_DISTANCE
        sRayDistances[r] = ray.a;
#else
        sRays[r] = ray;
        sRayDirections[r] = float4(DDGIRayDirection(r, rayCount, gRayRotation), 0.0f);
#endif
        backfaces += (ray.a < 0.0f) ? 1u : 0u;
    }
    if (backfaces > 0)
    {
        InterlockedAdd(sBackfaces, backfaces);
    }
    GroupMemoryBarrierWithGroupSync();

    // 裏に当たったレイが多い点（物の中に埋まった点）は照り返しを測り直さない
    const bool buried = float(sBackfaces) > float(rayCount) * gBackfaceRatio;
#if !DDGI_BLEND_DISTANCE
    if (buried)
    {
        return;
    }
#endif

    // 最初の数回は平均を取り、回数が増えたら決まった割合で前の値を残す（初めての点は前の値を読まない）
    const float updateCount = probeData.w;
    const float hysteresis = min(gHysteresis, updateCount / (updateCount + 1.0f));

    const uint2 texel = groupThreadId.xy;
    const uint2 atlasTexel = atlasCoord * kTexels + texel;
    const bool interior = all(texel >= 1u) && all(texel <= kTexels - 2u);
    if (interior)
    {
#if DDGI_BLEND_DISTANCE
        // この画素に効くレイだけを、フレームに 1 回作った表で引く
        const float range = DDGIDistanceRange(gDDGIVolume, cascade);
        const uint texelIndex = (texel.y - 1) * (kTexels - 2) + (texel.x - 1);
        const uint entryCount = uint(gDDGIDistanceWeights.Load(int3(0, texelIndex, 0)).x);
        float2 sum = float2(0.0f, 0.0f);
        float weightSum = 0.0f;
        for (uint i = 0; i < entryCount; ++i)
        {
            const float2 entry = gDDGIDistanceWeights.Load(int3(1 + i, texelIndex, 0));
            const float rayDistance = min(abs(sRayDistances[uint(entry.x)]), range);
            sum += entry.y * float2(rayDistance, rayDistance * rayDistance);
            weightSum += entry.y;
        }
        const float2 measured = (weightSum > 1.0e-6f) ? sum / weightSum : float2(range, range * range);
        const float2 blended = (hysteresis > 0.0f) ? lerp(measured, gDDGIOutput[atlasTexel], hysteresis) : measured;
        gDDGIOutput[atlasTexel] = blended;
        sTile[texel.y * kTexels + texel.x] = float4(blended, 0.0f, 0.0f);
#else
        const float3 texelDirection = DDGITexelDirection(texel, kTexels);
        float3 sum = float3(0.0f, 0.0f, 0.0f);
        float weightSum = 0.0f;
        uint i = 0;
        for (; i + 4 <= rayCount; i += 4)
        {
            AccumulateIrradiance4(texelDirection, i, sum, weightSum);
        }
        for (; i < rayCount; ++i)
        {
            AccumulateIrradiance1(texelDirection, i, sum, weightSum);
        }
        const float3 measured = (weightSum > 1.0e-6f) ? sum / weightSum : float3(0.0f, 0.0f, 0.0f);
        const float3 encoded = pow(max(measured, 0.0f), 1.0f / kDDGIIrradianceGamma);
        const float3 blended = (hysteresis > 0.0f) ? lerp(encoded, gDDGIOutput[atlasTexel].rgb, hysteresis) : encoded;
        gDDGIOutput[atlasTexel] = float4(blended, 1.0f);
        sTile[texel.y * kTexels + texel.x] = float4(blended, 1.0f);
#endif
    }
    GroupMemoryBarrierWithGroupSync();

    if (!interior)
    {
        const uint2 source = DDGIBorderSource(texel, kTexels);
#if DDGI_BLEND_DISTANCE
        gDDGIOutput[atlasTexel] = sTile[source.y * kTexels + source.x].xy;
#else
        gDDGIOutput[atlasTexel] = sTile[source.y * kTexels + source.x];
#endif
    }

#if DDGI_BLEND_DISTANCE
    // 照り返しを測り直した点だけ、測り直した回数を数える（照り返しを書いた後のパスで 1 回だけ）
    if (groupIndex == 0 && !buried)
    {
        gDDGIProbeData[atlasCoord] = float4(probeData.xyz, min(updateCount + 1.0f, 65535.0f));
    }
#endif
}
