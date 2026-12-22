// ============================================================
// 物の映り込み：まわりの画素が撃ったレイを借りて混ぜる
// 借りたレイの当たった点が、この画素の面からはどの向きに見えるかを求め、
// その向きの光をこの面がどれだけ返すかで重みを付ける。
// 出力 = (面に入ってくる光の明るさ, 近い当たりを優先して平均した当たった距離)。
// ============================================================

#include "../Include/Common/Octahedral.hlsli"
#include "../Include/Common/ColorSpace.hlsli"
#include "../Include/Common/Sampling.hlsli"
#include "../Include/PBR/PBR.hlsli"
#include "../Include/RayTracing/RTReflectionCommon.hlsli"

Texture2D<float4> gReflectionTrace : register(t0);
Texture2D<float2> gReflectionDirection : register(t1);
Texture2D<float> gSceneDepth : register(t2);
Texture2D<float4> gNormalRoughness : register(t3);
RWTexture2D<float4> gResolvedOutput : register(u0);

/// @brief 借りる画素の数
static const uint kNeighborCount = 8;
/// @brief 借りる範囲の半径（映り込みのぼけの半径に対する割合）
static const float kSearchScale = 1.0f;
/// @brief 借りる範囲の半径の上限 [画素]
static const float kMaxSearchRadius = 32.0f;
/// @brief 借りたレイ 1 本の重みの上限（自分のレイの重みが 1 ほど）
static const float kMaxNeighborWeight = 4.0f;
/// @brief 1 本だけ明るいレイを抑える上限（残りのレイの平均の明るさに対する倍率）
static const float kOutlierLimit = 3.0f;
/// @brief 同じ面とみなす、面の高さの差（カメラからの距離に対する割合）
static const float kPlaneTolerance = 0.005f;

/// @brief 面が返す光のうち、光の側の微小面が互いに隠し合わない割合（Smith）
float SmithG1(float NdotL, float alpha2)
{
    return 2.0f * NdotL / (NdotL + sqrt(alpha2 + (1.0f - alpha2) * NdotL * NdotL));
}

/// @brief 光の向き L に対する微小面の分布
float MicrofacetDistribution(float3 N, float3 V, float3 L, float alpha2)
{
    return DistributionGGX(saturate(dot(N, normalize(V + L))), alpha2);
}

/// @brief 当たった距離 / (当たった距離 + カメラから面までの距離)
float DistanceFactor(float hitDistance, float viewDistance)
{
    return hitDistance / max(hitDistance + viewDistance, 1.0e-4f);
}

/// @brief 像を追うときの距離の平均に使う値（近い当たりほど大きく、遠い空はほぼ 0）
float NearHitWeight(float hitDistance, float viewDistance)
{
    const float nearness = 1.0f - DistanceFactor(hitDistance, viewDistance);
    return nearness * nearness * nearness * nearness;
}

/// @brief 自分とななめの 4 画素で、当たった距離の割合を平均する
float AverageDistanceFactor(int2 pixel, float centerHitDistance, float viewDistance)
{
    float sum = DistanceFactor(centerHitDistance, viewDistance);
    float count = 1.0f;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const int2 offset = int2((i & 1) != 0 ? 2 : -2, (i & 2) != 0 ? 2 : -2);
        const int2 neighbor = clamp(pixel + offset, int2(0, 0), int2(gWidth, gHeight) - 1);
        const float encoded = gReflectionTrace.Load(int3(neighbor, 0)).a;
        if (HasReflectionRay(encoded))
        {
            sum += DistanceFactor(DecodeHitDistance(encoded), viewDistance);
            count += 1.0f;
        }
    }
    return sum / count;
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchThreadId.xy;
    if (any(pixel >= uint2(gWidth, gHeight)))
    {
        return;
    }
    const float4 center = gReflectionTrace.Load(int3(pixel, 0));
    gResolvedOutput[pixel] = center;
    if (!HasReflectionRay(center.a))
    {
        return;
    }
    const float centerDistance = DecodeHitDistance(center.a);

    const float4 normalRoughness = gNormalRoughness.Load(int3(pixel, 0));
    const float alpha = saturate(normalRoughness.a) * saturate(normalRoughness.a);
    const float alpha2 = max(alpha * alpha, 1.0e-8f);
    const float3 N = DecodeGBufferNormal(normalRoughness);
    const float3 position = PositionOnRay(pixel, gSceneDepth.Load(int3(pixel, 0)));
    const float viewDistance = max(length(gViewPosition - position), 1.0e-4f);
    const float3 V = (gViewPosition - position) / viewDistance;

    // ぼけが 1 画素に満たない面（鏡と、物に接している所）は自分のレイだけを使う
    const float distanceFactor = AverageDistanceFactor(int2(pixel), centerDistance, viewDistance);
    const float radius = min(ReflectionBlurRadius(alpha, distanceFactor) * kSearchScale, kMaxSearchRadius);
    if (radius < 0.5f)
    {
        return;
    }

    const float3 centerDirection = OctahedralDecode(gReflectionDirection.Load(int3(pixel, 0)));
    float3 colors[kNeighborCount + 1];
    float weights[kNeighborCount + 1];
    colors[0] = center.rgb;
    weights[0] = max(SmithG1(saturate(dot(N, centerDirection)), alpha2), 1.0e-3f);
    uint count = 1;
    float weightSum = weights[0];
    float luminanceSum = Luminance(center.rgb) * weightSum;
    float nearSum = NearHitWeight(centerDistance, viewDistance) * weightSum;
    float movingSum = IsMovingHit(center.a) ? weightSum : 0.0f;

    const float rotation = TWO_PI * UintToUnitFloat(PcgHash(
        pixel.x * 73856093u ^ pixel.y * 19349663u ^ gFrameIndex * 83492791u));
    [loop]
    for (uint i = 0; i < kNeighborCount; ++i)
    {
        // 円の中へ均等に散らした点
        const float angle = rotation + 2.39996323f * float(i);
        const float reach = radius * sqrt((float(i) + 0.5f) / float(kNeighborCount));
        const int2 neighbor = int2(round(float2(pixel) + float2(cos(angle), sin(angle)) * reach));
        if (any(neighbor < 0) || any(neighbor >= int2(gWidth, gHeight)) || all(neighbor == int2(pixel)))
        {
            continue;
        }
        const float4 trace = gReflectionTrace.Load(int3(neighbor, 0));
        if (!HasReflectionRay(trace.a))
        {
            continue;
        }
        const float traceDistance = DecodeHitDistance(trace.a);

        // 同じ面の上の画素だけから借りる
        const float3 neighborPosition = PositionOnRay(uint2(neighbor), gSceneDepth.Load(int3(neighbor, 0)));
        if (abs(dot(neighborPosition - position, N)) > kPlaneTolerance * viewDistance + 0.5f * length(neighborPosition - position) * alpha)
        {
            continue;
        }

        // 借りたレイが当たった点への、この画素からの向き
        const float3 neighborDirection = OctahedralDecode(gReflectionDirection.Load(int3(neighbor, 0)));
        const float3 L = normalize(neighborPosition + neighborDirection * traceDistance - position);
        const float NdotL = dot(N, L);
        if (NdotL <= 0.0f)
        {
            continue;
        }

        // この面がその向きの光を返す量 / となりの面がその向きを選んだ確率
        const float4 neighborNormalRoughness = gNormalRoughness.Load(int3(neighbor, 0));
        const float neighborRoughness = saturate(neighborNormalRoughness.a);
        const float neighborAlpha2 = max(neighborRoughness * neighborRoughness * neighborRoughness * neighborRoughness, 1.0e-8f);
        const float neighborPdf = MicrofacetDistribution(DecodeGBufferNormal(neighborNormalRoughness),
            normalize(gViewPosition - neighborPosition), neighborDirection, neighborAlpha2);
        const float weight = min(
            MicrofacetDistribution(N, V, L, alpha2) * SmithG1(NdotL, alpha2) / max(neighborPdf, 1.0e-6f),
            kMaxNeighborWeight);

        colors[count] = trace.rgb;
        weights[count] = weight;
        ++count;
        luminanceSum += Luminance(trace.rgb) * weight;
        nearSum += NearHitWeight(traceDistance, viewDistance) * weight;
        movingSum += IsMovingHit(trace.a) ? weight : 0.0f;
        weightSum += weight;
    }

    // 1 本だけ飛び抜けて明るいレイを、残りのレイの平均に合わせて抑える
    float3 radianceSum = float3(0.0f, 0.0f, 0.0f);
    [loop]
    for (uint ray = 0; ray < count; ++ray)
    {
        const float luminance = Luminance(colors[ray]);
        const float othersWeight = weightSum - weights[ray];
        const float limit = kOutlierLimit * max(luminanceSum - luminance * weights[ray], 0.0f) / max(othersWeight, 1.0e-4f);
        const float scale = (othersWeight > 0.2f * weights[ray] && luminance > limit) ? limit / luminance : 1.0f;
        radianceSum += colors[ray] * scale * weights[ray];
    }

    const float nearness = max(sqrt(sqrt(nearSum / weightSum)), 1.0e-4f);
    const float hitDistance = min(viewDistance * (1.0f / nearness - 1.0f), gMaxRayDistance);
    gResolvedOutput[pixel] = float4(radianceSum / weightSum, EncodeHitDistance(hitDistance, movingSum > 0.1f * weightSum));
}
