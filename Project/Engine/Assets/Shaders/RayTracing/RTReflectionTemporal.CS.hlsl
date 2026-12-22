// ============================================================
// 物の映り込み：前のフレームの結果と重ねる
// 前のフレームの同じ所を 2 通りで探す。
//   面の動き … 面の模様と一緒に動く（粗い面に合う）
//   像の動き … 当たった距離だけ面の奥にある点と一緒に動く（鏡に近い面に合う）
// 像の動きを主に使い、面の動きの方がずっと今の色に近いときだけそちらへ寄せる。
// まわりの色の範囲に収めてから混ぜる。
// 出力 = (面に入ってくる光の明るさ, 重ねた数) と、次のフレームが同じ面かを確かめる値。
// ============================================================

#include "../Include/Common/Octahedral.hlsli"
#include "../Include/Common/Sampling.hlsli"
#include "../Include/RayTracing/RTReflectionCommon.hlsli"

Texture2D<float4> gResolved : register(t0);            // rgb = 明るさ / a = 当たった距離
Texture2D<float> gSceneDepth : register(t1);
Texture2D<float4> gNormalRoughness : register(t2);
Texture2D<float4> gMotionVector : register(t3);
Texture2D<float4> gHistory : register(t4);             // rgb = 明るさ / a = 重ねた数
Texture2D<float4> gHistoryGuide : register(t5);        // xy = 法線（八面体） / z = 粗さ / w = カメラからの奥行き（0 = 無し）
RWTexture2D<float4> gHistoryOutput : register(u0);
RWTexture2D<float4> gHistoryGuideOutput : register(u1);

/// @brief 同じ面とみなす、面の高さの差（カメラからの距離に対する割合）
static const float kPlaneTolerance = 0.01f;
/// @brief 動く面で同じ面とみなす、奥行きの差の割合
static const float kMovingDepthTolerance = 0.05f;
/// @brief 重ねる数が上限に届く、ぼけの半径 [画素]
static const float kFullHistoryRadius = 6.0f;
/// @brief 動く物が映った画素で重ねる数の上限
static const float kMovingHitMaxFrames = 8.0f;
/// @brief 面の動きで読んだ色の重み（像の動きで読んだ色に対する割合）
static const float kSurfaceMotionWeight = 0.1f;
/// @brief 前の色を収める範囲（まわりの色のばらつきに対する割合。左 = 鏡に近い面、右 = ぼけの大きい面）
static const float2 kHistoryClampScale = float2(1.0f, 0.75f);

float3 RGBToYCoCg(float3 c)
{
    return float3(0.25f * c.r + 0.5f * c.g + 0.25f * c.b, 0.5f * (c.r - c.b), -0.25f * c.r + 0.5f * c.g - 0.25f * c.b);
}

float3 YCoCgToRGB(float3 c)
{
    return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

/// @brief 前のフレームから読んだ値
struct HistorySample
{
    float3 color;  // YCoCg
    float frames;
    bool valid;
};

/// @brief 前のフレームの画像を 2x2 の線形補間で読む（同じ面の画素だけを使う）
/// @param motion      今の画素までの動き（NDC・ジッタを除く）
/// @param movingSurface 面そのものが動いている（面の高さでなく奥行きで比べる）
HistorySample SampleHistory(uint2 pixel, float2 motion, float3 position, float3 N, float roughness,
    float viewDepth, float planeTolerance, bool movingSurface)
{
    HistorySample result;
    result.color = float3(0.0f, 0.0f, 0.0f);
    result.frames = 0.0f;
    result.valid = false;

    const float2 previous = float2(pixel) - motion * float2(0.5f, -0.5f) * float2(gWidth, gHeight);
    const int2 base = int2(floor(previous));
    const float2 blend = previous - float2(base);
    const float normalLimit = lerp(0.98f, 0.8f, saturate(roughness * 2.0f));

    float weightSum = 0.0f;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const int2 tap = base + int2(i & 1, i >> 1);
        if (any(tap < 0) || any(tap >= int2(gWidth, gHeight)))
        {
            continue;
        }
        const float4 guide = gHistoryGuide.Load(int3(tap, 0));
        if (guide.w <= 0.0f || abs(guide.z - roughness) > 0.1f || dot(OctahedralDecode(guide.xy), N) < normalLimit)
        {
            continue;
        }
        if (movingSurface)
        {
            if (abs(guide.w - viewDepth) > kMovingDepthTolerance * viewDepth)
            {
                continue;
            }
        }
        else
        {
            const float3 previousPosition = gPrevViewPosition
                + (gPrevRayOrigin + gPrevRayStepX * float(tap.x) + gPrevRayStepY * float(tap.y)) * guide.w;
            if (abs(dot(previousPosition - position, N)) > planeTolerance)
            {
                continue;
            }
        }
        const float weight = ((i & 1) != 0 ? blend.x : 1.0f - blend.x) * ((i >> 1) != 0 ? blend.y : 1.0f - blend.y);
        const float4 value = gHistory.Load(int3(tap, 0));
        result.color += value.rgb * weight;
        result.frames += value.a * weight;
        weightSum += weight;
    }
    if (weightSum > 0.01f)
    {
        result.color = RGBToYCoCg(result.color / weightSum);
        result.frames /= weightSum;
        result.valid = result.frames >= 1.0f;
    }
    return result;
}

/// @brief ワールドの点の、前のフレームからの動き（NDC・ジッタを除く）
float2 CameraMotion(float3 position, float2 ndc)
{
    const float4 clip = mul(float4(position, 1.0f), gPrevViewProj);
    return clip.w > 1.0e-4f ? ndc - clip.xy / clip.w - gJitterDelta : float2(10.0f, 10.0f);
}

/// @brief 面の曲がり具合（1 / 半径 [1/m]・ふくらんだ面が正。へこんだ面は 0）
float SurfaceCurvature(int2 pixel, float3 position, float3 N, float viewDistance)
{
    float curvature = 0.0f;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const int2 offset = (i < 2) ? int2(i == 0 ? 2 : -2, 0) : int2(0, i == 2 ? 2 : -2);
        const int2 neighbor = clamp(pixel + offset, int2(0, 0), int2(gWidth, gHeight) - 1);
        const float depth = gSceneDepth.Load(int3(neighbor, 0));
        const float3 edge = PositionOnRay(uint2(neighbor), depth) - position;
        const float length2 = dot(edge, edge);
        if (IsBackgroundDepth(depth) || length2 < 1.0e-10f || length2 > 0.01f * viewDistance * viewDistance)
        {
            continue;
        }
        const float3 neighborNormal = DecodeGBufferNormal(gNormalRoughness.Load(int3(neighbor, 0)));
        curvature = max(curvature, dot(neighborNormal - N, edge) / length2);
    }
    return curvature;
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchThreadId.xy;
    if (any(pixel >= uint2(gWidth, gHeight)))
    {
        return;
    }
    const float4 current = gResolved.Load(int3(pixel, 0));
    gHistoryOutput[pixel] = float4(current.rgb, 0.0f);
    gHistoryGuideOutput[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (!HasReflectionRay(current.a))
    {
        return;
    }

    const float ndcDepth = gSceneDepth.Load(int3(pixel, 0));
    const float4 normalRoughness = gNormalRoughness.Load(int3(pixel, 0));
    const float roughness = saturate(normalRoughness.a);
    const float alpha = roughness * roughness;
    const float3 N = DecodeGBufferNormal(normalRoughness);
    const float2 ndc = PixelToNDC(pixel);
    const float viewDepth = ViewDepth(ndcDepth);
    const float3 position = gViewPosition + ViewRay(float2(pixel)) * viewDepth;
    const float viewDistance = max(length(gViewPosition - position), 1.0e-4f);
    const float3 V = (gViewPosition - position) / viewDistance;
    const float hitDistance = DecodeHitDistance(current.a);
    gHistoryGuideOutput[pixel] = float4(OctahedralEncode(N), roughness, viewDepth);

    // 重ねる数の上限：ぼけの大きい所ほど長く重ね、鏡と物に接している所は重ねない
    const float radius = ReflectionBlurRadius(alpha, hitDistance / max(hitDistance + viewDistance, 1.0e-4f));
    const float blurAmount = saturate(radius / kFullHistoryRadius);
    float maxFrames = lerp(1.0f, gMaxHistoryFrames, blurAmount);
    if (IsMovingHit(current.a))
    {
        maxFrames = min(maxFrames, kMovingHitMaxFrames);
    }
    if (gHistoryValid == 0 || maxFrames <= 1.0f)
    {
        gHistoryOutput[pixel] = float4(current.rgb, 1.0f);
        return;
    }

    // 今のまわりの色の平均とばらつき（ぼけの大きい所は 1 画素おきに読む）
    const int spread = blurAmount > 0.5f ? 2 : 1;
    float3 mean = float3(0.0f, 0.0f, 0.0f);
    float3 squareMean = float3(0.0f, 0.0f, 0.0f);
    float count = 0.0f;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            const int2 neighbor = clamp(int2(pixel) + int2(x, y) * spread, int2(0, 0), int2(gWidth, gHeight) - 1);
            const float4 value = gResolved.Load(int3(neighbor, 0));
            if (!HasReflectionRay(value.a))
            {
                continue;
            }
            const float3 color = RGBToYCoCg(value.rgb);
            mean += color;
            squareMean += color * color;
            count += 1.0f;
        }
    }
    mean /= count;
    const float3 deviation = sqrt(max(squareMean / count - mean * mean, 0.0f));

    // 面の動きと像の動き
    const float2 surfaceMotion = gMotionVector.Load(int3(pixel, 0)).xy - gJitterDelta;
    const float2 staticMotion = CameraMotion(position, ndc);
    const bool movingSurface = any(abs(surfaceMotion - staticMotion) * float2(gWidth, gHeight) > 1.0f);
    const float curvature = SurfaceCurvature(int2(pixel), position, N, viewDistance);
    const float imageDistance = hitDistance / (1.0f + 2.0f * curvature * hitDistance / max(dot(N, V), 0.1f));
    const float2 imageMotion = CameraMotion(position - V * imageDistance, ndc);

    const float planeTolerance = kPlaneTolerance * viewDistance;
    const HistorySample surfaceHistory =
        SampleHistory(pixel, surfaceMotion, position, N, roughness, viewDepth, planeTolerance, movingSurface);
    HistorySample imageHistory =
        SampleHistory(pixel, imageMotion, position, N, roughness, viewDepth, planeTolerance, false);
    imageHistory.valid = imageHistory.valid && !movingSurface;

    // 2 つの前の色を、今のまわりの色に近いほど多く使う
    const float3 tolerance = deviation + 0.02f * mean.x + 1.0e-4f;
    const float surfaceDifference = abs(surfaceHistory.color.x - mean.x) / tolerance.x;
    const float imageDifference = abs(imageHistory.color.x - mean.x) / tolerance.x;
    const float surfaceWeight = surfaceHistory.valid ? kSurfaceMotionWeight / (0.1f + surfaceDifference * surfaceDifference) : 0.0f;
    const float imageWeight = imageHistory.valid ? 1.0f / (0.1f + imageDifference * imageDifference) : 0.0f;
    const float weightSum = surfaceWeight + imageWeight;
    if (weightSum <= 0.0f)
    {
        gHistoryOutput[pixel] = float4(current.rgb, 1.0f);
        return;
    }
    const float3 history = (surfaceHistory.color * surfaceWeight + imageHistory.color * imageWeight) / weightSum;
    float frames = (surfaceHistory.frames * surfaceWeight + imageHistory.frames * imageWeight) / weightSum;

    // まわりの色の範囲に収め、大きくはみ出した分だけ重ねた数を減らす
    const float clampScale = lerp(kHistoryClampScale.x, kHistoryClampScale.y, blurAmount);
    const float3 extent = tolerance * clampScale;
    const float3 clipped = clamp(history, mean - extent, mean + extent);
    const float excess = abs(history.x - clipped.x) / extent.x;
    frames = min(frames * saturate(1.0f - 0.5f * excess) + 1.0f, maxFrames);

    // 明るい 1 点の重みを下げて混ぜる
    const float3 currentColor = RGBToYCoCg(current.rgb);
    const float currentWeight = (1.0f / frames) / (1.0f + currentColor.x);
    const float historyWeight = (1.0f - 1.0f / frames) / (1.0f + clipped.x);
    const float3 result = max(YCoCgToRGB(
        (currentColor * currentWeight + clipped * historyWeight) / (currentWeight + historyWeight)), 0.0f);

    const float random = UintToUnitFloat(PcgHash(pixel.x * 73856093u ^ pixel.y * 19349663u ^ gFrameIndex * 83492791u));
    gHistoryOutput[pixel] = float4(StochasticRoundToHalf(result, random), frames);
}
