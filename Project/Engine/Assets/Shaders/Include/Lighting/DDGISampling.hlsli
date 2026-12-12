#ifndef DDGI_SAMPLING_HLSLI
#define DDGI_SAMPLING_HLSLI

// ============================================================
// 動く光の照り返し（DDGI）を読む
// 面の点のまわりの 8 つの点の照り返しを、距離・向き・壁の向こうかどうかで重みを付けて混ぜる。
// 値は「放射照度 / π」（空の光の SH9 と同じ単位。アルベドを掛ければ拡散の明るさ）。
// 呼ぶ側が DDGI_VISIBILITY_RAYS を定義し、float DDGIProbeVisibility(float3 from, float3 to, float radius)
// （to を中心とする半径 radius の円のうち from から見える割合 0〜1 / 負 = 確かめない）を先に宣言すると、
// 点から見た距離の揺れが大きく壁の向こうか言い切れない点のうち、見えないとしたときに結果が目に見えて
// 変わる点だけ、レイで見える割合を確かめる。
// ============================================================

#include "DDGICommon.hlsli"

/// @brief 重みがこれより小さい点を、さらに小さくする境目（暗い所へ明るい点が漏れるのを抑える）
static const float kDDGIWeightCrushThreshold = 0.2f;
/// @brief 距離の揺れ（標準偏差）÷ 点までの距離がこの値を超えると、レイの結果を混ぜ始める
static const float kDDGIVisibilityRayBlendStart = 0.25f;
/// @brief 距離の揺れ ÷ 点までの距離がこの値以上なら、レイの結果だけを使う
static const float kDDGIVisibilityRayBlendFull = 0.5f;
/// @brief 点までの距離と距離の平均の差が、揺れのこの倍より小さいときだけレイで確かめる
static const float kDDGIVisibilityRayBand = 3.0f;
/// @brief レイで見える割合を測るとき、点を囲む円の半径（点の間隔に対する割合）
static const float kDDGIVisibilityRayProbeRadius = 0.2f;
/// @brief 見えないとしたときに結果の明るさがこの割合より変わる見込みの点だけ、レイで確かめる
static const float kDDGIVisibilityRayMinChange = 0.01f;
/// @brief 明るさを求める重み（Rec.709）
static const float3 kDDGILuminanceWeights = float3(0.2126f, 0.7152f, 0.0722f);

/// @brief 1 段の読む位置と、まわりの 8 点の格子の手がかり
struct DDGICascadeCell
{
    uint cascade;
    float spacing;
    int3 counts;
    int3 baseGrid;
    int3 baseStorage;
    float3 alpha;           // 格子の中の位置（0〜1）
    float2 irradianceTexel; // 1 点の照り返しの画像の中で読む位置
    float3 biasedPosition;  // 法線と視線の向きへずらした読む位置
};

/// @brief まわりの 8 点の 1 つの、重みの材料と値
struct DDGICorner
{
    bool readable;          // 使わない点と、まだ一度も測っていない点は false
    float3 probePosition;   // ずらした後の点の位置
    float facing;           // 面の向きの重み（点が面の裏側にあるほど小さく、ただし 0 にはしない）
    float chebyshev;        // 壁の向こうの重み（点がその向きに見た距離の平均より遠ければ、見えていない見込みが高い）
    float variance;         // 点がその向きに見た距離の分散
    float meanDistance;     // 点がその向きに見た距離の平均
    float biasedDistance;   // 点から読む位置までの距離
    float trilinear;        // 格子の中の位置の重み
    float3 value;           // 照り返し（縮めた値を半分だけ戻した値）
};

/// @brief まわりの 8 点の 1 つを読む
/// @param corner 0〜7（ビット 0・1・2 が x・y・z の向きの隣）
DDGICorner DDGILoadCorner(
    DDGIVolume volume, DDGICascadeCell cell,
    Texture2D<float4> irradiance, Texture2D<float2> distance, Texture2D<float4> probeData, SamplerState linearClamp,
    float3 worldPosition, float3 normal, uint corner)
{
    const int3 offset = int3(corner & 1u, (corner >> 1) & 1u, (corner >> 2) & 1u);
    const int3 grid = cell.baseGrid + offset;
    int3 storage = cell.baseStorage + offset;
    storage -= cell.counts * int3(storage >= cell.counts);
    const uint2 atlasCoord = DDGIProbeAtlasCoord(volume, cell.cascade, uint3(storage));
    const float4 data = DDGILoadProbeData(probeData, atlasCoord);

    DDGICorner result;
    result.readable = DDGIProbeIsReadable(data);
    result.probePosition = DDGIGridPosition(volume, cell.cascade, grid) + data.xyz;

    const float3 toProbe = normalize(result.probePosition - worldPosition);
    const float wrap = (dot(toProbe, normal) + 1.0f) * 0.5f;
    result.facing = wrap * wrap + 0.2f;

    const float3 probeToBiased = cell.biasedPosition - result.probePosition;
    result.biasedDistance = length(probeToBiased);
    const float3 probeToBiasedDir = probeToBiased / max(result.biasedDistance, 1.0e-4f);
    const float2 moments = distance.SampleLevel(
        linearClamp, DDGIAtlasUV(atlasCoord, probeToBiasedDir, kDDGIDistanceTexels, volume.distanceTexelSize), 0.0f);
    result.meanDistance = moments.x;
    result.variance = abs(moments.x * moments.x - moments.y);
    result.chebyshev = 1.0f;
    if (result.biasedDistance > moments.x)
    {
        const float excess = result.biasedDistance - moments.x;
        result.chebyshev = result.variance / max(result.variance + excess * excess, 1.0e-8f);
        result.chebyshev = result.chebyshev * result.chebyshev * result.chebyshev;
    }

    const float3 trilinear = lerp(1.0f - cell.alpha, cell.alpha, float3(offset));
    result.trilinear = max(trilinear.x * trilinear.y * trilinear.z, 0.001f);

    const float3 encoded = irradiance.SampleLevel(linearClamp,
        DDGIAtlasUVFromTexel(atlasCoord, cell.irradianceTexel, kDDGIIrradianceTexels, volume.irradianceTexelSize), 0.0f).rgb;
    result.value = DDGIHalfDecodeIrradiance(encoded);
    return result;
}

/// @brief 点の重み（壁の向こうの重みを与えて求める）
float DDGICornerWeight(DDGICorner corner, float chebyshev)
{
    float weight = corner.facing * max(chebyshev, 0.05f);
    weight = max(weight, 1.0e-6f);
    if (weight < kDDGIWeightCrushThreshold)
    {
        weight *= weight * weight / (kDDGIWeightCrushThreshold * kDDGIWeightCrushThreshold);
    }
    return weight * corner.trilinear;
}

#ifdef DDGI_VISIBILITY_RAYS
/// @brief レイで見える割合を確かめるとき、その結果を壁の向こうの重みへ混ぜる割合（0 = 確かめない）
/// @details 距離の揺れが大きく、点までの距離がその揺れの幅の中にある向きほど大きい
float DDGIVisibilityRayBlend(DDGICorner corner)
{
    const float deviation = sqrt(corner.variance);
    if (!corner.readable || abs(corner.biasedDistance - corner.meanDistance) >= kDDGIVisibilityRayBand * deviation)
    {
        return 0.0f;
    }
    return saturate((deviation / max(corner.biasedDistance, 1.0e-4f) - kDDGIVisibilityRayBlendStart)
        / (kDDGIVisibilityRayBlendFull - kDDGIVisibilityRayBlendStart));
}
#endif

/// @brief 1 段の点から照り返しを読む
/// @param toViewer 面から視点への向き（読む位置を視点の側へずらす）
/// @return rgb = 照り返し（強さを掛ける前）/ a = 重みの合計（0 = 読める点が無い）
float4 DDGISampleCascade(
    DDGIVolume volume, uint cascade,
    Texture2D<float4> irradiance, Texture2D<float2> distance, Texture2D<float4> probeData, SamplerState linearClamp,
    float3 worldPosition, float3 normal, float3 toViewer)
{
    DDGICascadeCell cell;
    cell.cascade = cascade;
    cell.spacing = volume.cascadeOriginSpacing[cascade].w;
    cell.counts = int3(DDGIProbeCounts(volume));
    cell.biasedPosition = worldPosition + (normal * volume.normalBias + toViewer * volume.viewBias) * cell.spacing;
    const float3 local = (cell.biasedPosition - volume.cascadeOriginSpacing[cascade].xyz) / cell.spacing;
    if (any(local < 0.0f) || any(local > float3(cell.counts - 1)))
    {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    cell.baseGrid = clamp(int3(floor(local)), int3(0, 0, 0), cell.counts - 2);
    cell.alpha = saturate(local - float3(cell.baseGrid));
    // 置き場は基準の点だけ巡回で求め、隣の点は 1 足して端で折り返す
    cell.baseStorage = int3(DDGIStorageFromGrid(volume, cascade, cell.baseGrid));
    // 照り返しは面の向きで読むので、1 点の画像の中の位置は 8 点で同じ
    cell.irradianceTexel = DDGIOctahedralTexel(normal, kDDGIIrradianceTexels);

    // 縮めた値を半分だけ戻して混ぜ、最後に残りを戻す（暗い所の混ざり方を見た目に近づける）
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float weightSum = 0.0f;
#ifdef DDGI_VISIBILITY_RAYS
    uint rayCorners = 0u;
#endif
    [unroll]
    for (uint corner = 0; corner < 8; ++corner)
    {
        const DDGICorner c = DDGILoadCorner(
            volume, cell, irradiance, distance, probeData, linearClamp, worldPosition, normal, corner);
        const float weight = DDGICornerWeight(c, c.chebyshev);
        sum += c.readable ? weight * c.value : float3(0.0f, 0.0f, 0.0f);
        weightSum += c.readable ? weight : 0.0f;
#ifdef DDGI_VISIBILITY_RAYS
        rayCorners |= (DDGIVisibilityRayBlend(c) > 0.0f) ? (1u << corner) : 0u;
#endif
    }

#ifdef DDGI_VISIBILITY_RAYS
    // 距離の揺れが大きい点は、見えないとしたときに結果の明るさが目に見えて変わる見込みのときだけ、
    // レイで見える割合を確かめて重みを直す
    [loop]
    while (rayCorners != 0u && weightSum > 0.0f)
    {
        const uint corner = firstbitlow(rayCorners);
        rayCorners &= rayCorners - 1u;
        const DDGICorner c = DDGILoadCorner(
            volume, cell, irradiance, distance, probeData, linearClamp, worldPosition, normal, corner);
        const float rayBlend = DDGIVisibilityRayBlend(c);
        const float weight = DDGICornerWeight(c, c.chebyshev);
        const float hiddenWeight = DDGICornerWeight(c, lerp(c.chebyshev, 0.0f, rayBlend));
        const float currentLuminance = dot(sum, kDDGILuminanceWeights) / weightSum;
        const float hiddenLuminance = dot(sum + (hiddenWeight - weight) * c.value, kDDGILuminanceWeights)
            / max(weightSum + hiddenWeight - weight, 1.0e-8f);
        if (abs(hiddenLuminance - currentLuminance) <= kDDGIVisibilityRayMinChange * max(currentLuminance, 1.0e-4f))
        {
            continue;
        }
        const float visibility = DDGIProbeVisibility(
            cell.biasedPosition, c.probePosition, cell.spacing * kDDGIVisibilityRayProbeRadius);
        if (visibility < 0.0f)
        {
            continue;
        }
        const float tracedWeight = DDGICornerWeight(c, lerp(c.chebyshev, visibility, rayBlend));
        sum += (tracedWeight - weight) * c.value;
        weightSum += tracedWeight - weight;
    }
#endif

    if (weightSum <= 0.0f)
    {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    const float3 blended = sum / weightSum;
    return float4(blended * blended, weightSum);
}

/// @brief 段の入れ物の端に近いほど小さくなる重み（端で 0・端から点の間隔 1 つ分の内側で 1）
float DDGICascadeEdgeWeight(DDGIVolume volume, uint cascade, float3 worldPosition)
{
    const float spacing = volume.cascadeOriginSpacing[cascade].w;
    const float3 local = (worldPosition - volume.cascadeOriginSpacing[cascade].xyz) / spacing;
    const float3 inside = min(local, float3(DDGIProbeCounts(volume) - 1u) - local);
    return saturate(min(inside.x, min(inside.y, inside.z)));
}

/// @brief 面の点の照り返しを読む（細かい段から順に読み、段の端では次の段と混ぜる）
/// @param cascadeWeights 段ごとに使った割合（x = 段 0・y = 段 1・z = 段 2）
/// @return rgb = 照り返し（強さを掛ける前）/ a = 点の値を使う割合（いちばん外の段の端ほど小さい。0 = どの段の外か、読める点が無い）
/// @details 呼ぶ側は a で空の光の拡散と混ぜる
float4 DDGISampleIrradianceCascades(
    DDGIVolume volume,
    Texture2D<float4> irradiance, Texture2D<float2> distance, Texture2D<float4> probeData, SamplerState linearClamp,
    float3 worldPosition, float3 normal, float3 toViewer, out float3 cascadeWeights)
{
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float remaining = 1.0f;
    cascadeWeights = float3(0.0f, 0.0f, 0.0f);
    [loop]
    for (uint cascade = 0; cascade < min(volume.cascadeCount, kDDGIMaxCascades); ++cascade)
    {
        const float edge = DDGICascadeEdgeWeight(volume, cascade, worldPosition);
        if (edge <= 0.0f)
        {
            continue;
        }
        const float4 result = DDGISampleCascade(
            volume, cascade, irradiance, distance, probeData, linearClamp, worldPosition, normal, toViewer);
        if (result.a <= 0.0f)
        {
            continue;
        }
        const float weight = remaining * edge;
        sum += weight * result.rgb;
        cascadeWeights += weight * float3(cascade == 0u, cascade == 1u, cascade == 2u);
        remaining -= weight;
        if (remaining <= 1.0e-3f)
        {
            break;
        }
    }
    const float used = 1.0f - remaining;
    return (used > 0.0f) ? float4(sum / used, used) : float4(0.0f, 0.0f, 0.0f, 0.0f);
}

/// @brief 面の点の照り返しを読む（DDGISampleIrradianceCascades の段ごとの割合を使わない形）
float4 DDGISampleIrradiance(
    DDGIVolume volume,
    Texture2D<float4> irradiance, Texture2D<float2> distance, Texture2D<float4> probeData, SamplerState linearClamp,
    float3 worldPosition, float3 normal, float3 toViewer)
{
    float3 cascadeWeights;
    return DDGISampleIrradianceCascades(volume, irradiance, distance, probeData, linearClamp,
        worldPosition, normal, toViewer, cascadeWeights);
}

#endif // DDGI_SAMPLING_HLSLI
