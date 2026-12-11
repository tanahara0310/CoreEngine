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

    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float weightSum = 0.0f;
    [unroll]
    for (uint corner = 0; corner < 8; ++corner)
    {
        const int3 offset = int3(corner & 1u, (corner >> 1) & 1u, (corner >> 2) & 1u);
        const int3 grid = baseGrid + offset;
        const uint2 atlasCoord = DDGIProbeAtlasCoord(volume, cascade, DDGIStorageFromGrid(volume, cascade, grid));
        const float4 data = DDGILoadProbeData(probeData, atlasCoord);
        if (data.w < 1.0f)
        {
            // まだ一度も測っていない点は数えない
            continue;
        }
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
        const float3 encoded = irradiance.SampleLevel(
            linearClamp, DDGIAtlasUV(atlasCoord, normal, kDDGIIrradianceTexels, volume.irradianceTexelSize), 0.0f).rgb;
        sum += weight * pow(max(encoded, 0.0f), kDDGIIrradianceGamma * 0.5f);
        weightSum += weight;
    }
    if (weightSum <= 0.0f)
    {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    const float3 blended = sum / weightSum;
    return float4(blended * blended, weightSum);
}

/// @brief 面の点の照り返しを読む（点を含むいちばん細かい段から）
/// @return rgb = 照り返し（強さを掛ける前）/ a = 重みの合計（0 = 入れ物の外か、読める点が無い）
float4 DDGISampleIrradiance(
    DDGIVolume volume,
    Texture2D<float4> irradiance, Texture2D<float2> distance, Texture2D<float4> probeData, SamplerState linearClamp,
    float3 worldPosition, float3 normal, float3 toViewer)
{
    for (uint cascade = 0; cascade < min(volume.cascadeCount, kDDGIMaxCascades); ++cascade)
    {
        const float4 result = DDGISampleCascade(
            volume, cascade, irradiance, distance, probeData, linearClamp, worldPosition, normal, toViewer);
        if (result.a > 0.0f)
        {
            return result;
        }
    }
    return float4(0.0f, 0.0f, 0.0f, 0.0f);
}

#endif // DDGI_SAMPLING_HLSLI
