// ============================================================
// 動く光の照り返し（DDGI）：このフレームに撃ったレイの結果を、点の画像へ少しずつ混ぜる
// 1 グループ = 1 点・1 スレッド = 点の画像の 1 画素（縁を含む）。
// 内側の画素はレイの結果を向きで重み付けして平均し、前の値と混ぜる（照り返しは縮める前の値で混ぜてから縮めて持つ）。距離の画素に効くレイは、
// フレームに 1 回作った表（DDGIDistanceWeights.CS.hlsl）で引く。縁の画素は内側の画素を写す
// （読むときの補間が、八面体の折り返しの向こう側とつながるように）。
// 使わない点（DDGIProbeState.CS.hlsl が決める）は混ぜない（測る段もレイを撃たない）。
// 照り返しの画像のアルファには、画素ごとの明るさ（縮める前の値）の最近の数回の平均を持つ。これと前の値の
// 差を点の中で足し、明るさの和に比べて大きい点は、大きく変わったとみなして測り始めと同じ平均の取り方に
// 戻し、距離の段も同じ回数で速く混ぜる。
// DDGI_BLEND_DISTANCE が 0 なら照り返し、1 なら距離（平均と二乗の平均）を混ぜる。
// ============================================================

#include "DDGIUpdate.hlsli"
#include "../../Include/Common/Sampling.hlsli"

#if DDGI_BLEND_DISTANCE
static const uint kTexels = kDDGIDistanceTexels;
#else
static const uint kTexels = kDDGIIrradianceTexels;
#endif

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
// 画素ごとの明るさ（縮める前の値）の最近の平均と前の値の差、大きい方の明るさ。足し合わせて点の和にする
groupshared float2 sLuminance[kTexels * kTexels];

/// @brief 明るさを求める重み
static const float3 kDDGILuminanceWeights = float3(0.2126f, 0.7152f, 0.0722f);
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
    DDGIUpdateProbe(gDDGIVolume, slot, cascade, storage);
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

    const float updateCount = probeData.w;
    const uint2 texel = groupThreadId.xy;
    const uint2 atlasTexel = atlasCoord * kTexels + texel;
    const bool interior = all(texel >= 1u) && all(texel <= kTexels - 2u);
    // 半精度へ書く値を確率で丸める乱数（画素と回ごとに変える）
    const float roundRandom = UintToUnitFloat(PcgHash(
        PcgHash(gRandomSeed) ^ (atlasTexel.x * 73856093u) ^ (atlasTexel.y * 19349663u)));
#if DDGI_BLEND_DISTANCE
    // 最初の数回は平均を取り、回数が増えたら決まった割合で前の値を残す（初めての点は前の値を読まない）
    const float hysteresis = min(gHysteresis, updateCount / (updateCount + 1.0f));
    if (interior)
    {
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
        const float2 blended = StochasticRoundToHalf(
            (hysteresis > 0.0f) ? lerp(measured, gDDGIOutput[atlasTexel], hysteresis) : measured, roundRandom);
        gDDGIOutput[atlasTexel] = blended;
        sTile[texel.y * kTexels + texel.x] = float4(blended, 0.0f, 0.0f);
    }
#else
    const float4 previous = gDDGIOutput[atlasTexel];
    const float3 previousLinear = pow(max(previous.rgb, 0.0f), kDDGIIrradianceGamma);
    float3 measured = float3(0.0f, 0.0f, 0.0f);
    if (interior)
    {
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
        measured = (weightSum > 1.0e-6f) ? max(sum / weightSum, 0.0f) : float3(0.0f, 0.0f, 0.0f);
    }

    // 画素ごとの明るさ（縮める前の値）の最近の数回の平均を求める（初めての点は前の値を読まない）
    const float measuredLuminance = dot(measured, kDDGILuminanceWeights);
    const float previousLuminance = dot(previousLinear, kDDGILuminanceWeights);
    const float recentLuminance = (updateCount >= 1.0f)
        ? lerp(measuredLuminance, previous.a, gChangeHysteresis) : measuredLuminance;

    // 最近の平均と前の値の差、大きい方の明るさを点の中で足す
    sLuminance[groupIndex] = interior
        ? float2(abs(recentLuminance - previousLuminance), max(recentLuminance, previousLuminance))
        : float2(0.0f, 0.0f);
    GroupMemoryBarrierWithGroupSync();
    [unroll]
    for (uint stride = kTexels * kTexels / 2; stride > 0; stride >>= 1)
    {
        if (groupIndex < stride)
        {
            sLuminance[groupIndex] += sLuminance[groupIndex + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    // 差の和が明るさの和に比べて大きい点は、測り始めと同じ平均の取り方に戻して速く追う
    const float fastCount = gChangeHysteresis / max(1.0f - gChangeHysteresis, 1.0e-3f);
    const bool changed = gChangeThreshold > 0.0f && updateCount > fastCount
        && sLuminance[0].x > gChangeThreshold * sLuminance[0].y;
    const float blendCount = changed ? fastCount : updateCount;
    const float hysteresis = min(gHysteresis, blendCount / (blendCount + 1.0f));
    if (interior)
    {
        const float3 blendedLinear = (hysteresis > 0.0f) ? lerp(measured, previousLinear, hysteresis) : measured;
        const float3 blended = StochasticRoundToHalf(pow(blendedLinear, 1.0f / kDDGIIrradianceGamma), roundRandom);
        gDDGIOutput[atlasTexel] = float4(blended, recentLuminance);
        sTile[texel.y * kTexels + texel.x] = float4(blended, recentLuminance);
    }
    // 距離の段が同じ回数で混ぜ、回数を 1 足して書く
    if (groupIndex == 0 && changed)
    {
        gDDGIProbeData[atlasCoord] = float4(probeData.xyz, fastCount);
    }
#endif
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
