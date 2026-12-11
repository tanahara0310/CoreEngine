#ifndef DDGI_SAMPLING_HLSLI
#define DDGI_SAMPLING_HLSLI

// ============================================================
// 動く光の照り返し（DDGI）を読む
// 面の点のまわりの 8 つの点の照り返しを、距離・向き・壁の向こうかどうかで重みを付けて混ぜる。
// 値は「放射照度 / π」（空の光の SH9 と同じ単位。アルベドを掛ければ拡散の明るさ）。
// ============================================================

#include "DDGICommon.hlsli"

/// @brief 重みがこれより小さい点を、さらに小さくする境目（暗い所へ明るい点が漏れるのを抑える）
static const float kDDGIWeightCrushThreshold = 0.2f;

/// @brief 1 段の点から照り返しを読む
/// @param toViewer 面から視点への向き（読む位置を視点の側へずらす）
/// @return rgb = 照り返し（強さを掛ける前）/ a = 重みの合計（0 = 読める点が無い）
float4 DDGISampleCascade(
    DDGIVolume volume, uint cascade,
    Texture2D<float4> irradiance, Texture2D<float2> distance, Texture2D<float4> probeData, SamplerState linearClamp,
    float3 worldPosition, float3 normal, float3 toViewer)
{
    const float spacing = volume.cascadeOriginSpacing[cascade].w;
    const float3 origin = volume.cascadeOriginSpacing[cascade].xyz;
    const int3 counts = int3(DDGIProbeCounts(volume));

    const float3 biasedPosition = worldPosition + (normal * volume.normalBias + toViewer * volume.viewBias) * spacing;
    const float3 local = (biasedPosition - origin) / spacing;
    if (any(local < 0.0f) || any(local > float3(counts - 1)))
    {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    const int3 baseGrid = clamp(int3(floor(local)), int3(0, 0, 0), counts - 2);
    const float3 alpha = saturate(local - float3(baseGrid));
    // 置き場は基準の点だけ巡回で求め、隣の点は 1 足して端で折り返す
    const int3 baseStorage = int3(DDGIStorageFromGrid(volume, cascade, baseGrid));
    // 照り返しは面の向きで読むので、1 点の画像の中の位置は 8 点で同じ
    const float2 irradianceTexel = DDGIOctahedralTexel(normal, kDDGIIrradianceTexels);

    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float weightSum = 0.0f;
    [unroll]
    for (uint corner = 0; corner < 8; ++corner)
    {
        const int3 offset = int3(corner & 1u, (corner >> 1) & 1u, (corner >> 2) & 1u);
        const int3 grid = baseGrid + offset;
        int3 storage = baseStorage + offset;
        storage -= counts * int3(storage >= counts);
        const uint2 atlasCoord = DDGIProbeAtlasCoord(volume, cascade, uint3(storage));
        const float4 data = DDGILoadProbeData(probeData, atlasCoord);
        const float3 probePosition = DDGIGridPosition(volume, cascade, grid) + data.xyz;

        // 面の向きの重み（点が面の裏側にあるほど小さく、ただし 0 にはしない）
        const float3 toProbe = normalize(probePosition - worldPosition);
        const float wrap = (dot(toProbe, normal) + 1.0f) * 0.5f;
        float weight = wrap * wrap + 0.2f;

        // 壁の向こうの重み：点がその向きに見た距離の平均より遠ければ、見えていない見込みが高い
        const float3 probeToBiased = biasedPosition - probePosition;
        const float biasedDistance = length(probeToBiased);
        const float3 probeToBiasedDir = probeToBiased / max(biasedDistance, 1.0e-4f);
        const float2 moments = distance.SampleLevel(
            linearClamp, DDGIAtlasUV(atlasCoord, probeToBiasedDir, kDDGIDistanceTexels, volume.distanceTexelSize), 0.0f);
        float chebyshev = 1.0f;
        if (biasedDistance > moments.x)
        {
            const float variance = abs(moments.x * moments.x - moments.y);
            const float excess = biasedDistance - moments.x;
            chebyshev = variance / max(variance + excess * excess, 1.0e-8f);
            chebyshev = chebyshev * chebyshev * chebyshev;
        }
        weight *= max(chebyshev, 0.05f);
        weight = max(weight, 1.0e-6f);
        if (weight < kDDGIWeightCrushThreshold)
        {
            weight *= weight * weight / (kDDGIWeightCrushThreshold * kDDGIWeightCrushThreshold);
        }

        // 格子の中の位置の重み
        const float3 trilinear = lerp(1.0f - alpha, alpha, float3(offset));
        weight *= max(trilinear.x * trilinear.y * trilinear.z, 0.001f);

        // 縮めた値を半分だけ戻して混ぜ、最後に残りを戻す（暗い所の混ざり方を見た目に近づける）
        const float3 encoded = irradiance.SampleLevel(linearClamp,
            DDGIAtlasUVFromTexel(atlasCoord, irradianceTexel, kDDGIIrradianceTexels, volume.irradianceTexelSize), 0.0f).rgb;
        // 使わない点と、まだ一度も測っていない点は数えない
        const bool readable = DDGIProbeIsReadable(data);
        sum += readable ? weight * DDGIHalfDecodeIrradiance(encoded) : float3(0.0f, 0.0f, 0.0f);
        weightSum += readable ? weight : 0.0f;
    }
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
