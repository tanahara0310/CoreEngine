// ============================================================
// 大量のライトの照明：前のフレームまでの結果と重ねる
// 面の動きの分だけ戻した所から、同じ面の画素だけを読み、まわりの明るさの範囲に収めてから混ぜる。
// 明るさの範囲は、直近の数フレームだけの短い平均から決める。光や物が動いたら、長く重ねた値をそこまで引き戻す。
// 出力 = (明るさ, 重ねた数) の 2 枚と、(1 フレームぶんの明るさのばらつき, 短い平均) と、次のフレームが同じ面かを確かめる値。
// ============================================================

#include "ManyLightsCommon.hlsli"
#include "ManyLightsDenoise.hlsli"

StructuredBuffer<uint> gTiles : register(t0);
Texture2D<float4> gDiffuse : register(t1);          // rgb = 明るさ / a = 重ねるときの重み（0 = ライトを受けない）
Texture2D<float4> gSpecular : register(t2);
Texture2D<float> gSceneDepth : register(t3);
Texture2D<float4> gNormalRoughness : register(t4);
Texture2D<float4> gGBufferMotion : register(t5);
Texture2D<float4> gPreviousDiffuse : register(t6);  // rgb = 明るさ / a = 重ねた数
Texture2D<float4> gPreviousSpecular : register(t7);
Texture2D<float4> gPreviousDeviation : register(t8); // xy = 1 フレームぶんの明るさのばらつき / zw = 短い平均（拡散・つや）
Texture2D<uint> gPreviousGuide : register(t9);
Texture2D<float4> gDiffuseRest : register(t10);     // a = 光のうち、動いたライトの割合（くじの画素ごと）
SamplerState gSampler : register(s0);
RWTexture2D<float4> gDiffuseHistory : register(u0);
RWTexture2D<float4> gSpecularHistory : register(u1);
RWTexture2D<float4> gDeviation : register(u2);
RWTexture2D<uint> gHistoryGuide : register(u3);

/// @brief 同じ面とみなす、面の高さの差（カメラからの距離に対する割合）
static const float kPlaneTolerance = 0.01f;
/// @brief 動く面で同じ面とみなす、奥行きの差の割合
static const float kMovingDepthTolerance = 0.05f;
/// @brief 同じ面とみなす、法線どうしの内積の下限
static const float kNormalTolerance = 0.8f;
/// @brief 前の色を収める範囲（今フレームのまわりのばらつきに対する割合と、明るさに対する割合）
static const float2 kColorClampScale = float2(1.5f, 0.1f);
/// @brief 前の明るさを収める範囲（短い平均のまわりのばらつきに対する割合と、明るさに対する割合）
static const float2 kClampScale = float2(2.0f, 0.02f);
/// @brief 短い平均に、今フレームの値を混ぜる割合
static const float kFastBlend = 0.25f;
/// @brief ばらつきを前のフレームと混ぜる数の上限
static const float kDeviationMaxFrames = 12.0f;
/// @brief 動いたライトだけに照らされる画素の、重ねる数の上限
static const float kMovedMaxFrames = 3.0f;
/// @brief カメラが動く間、つやの像がこの割合（反射の広がりに対する）より流れないように、重ねる数を減らす
static const float kSpecularDrift = 0.5f;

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
    float4 diffuse;
    float4 specular;
    float4 deviation; // gPreviousDeviation と同じ並び
    bool valid;
};

/// @brief 前のフレームの画素が、今の画素と同じ面か
bool IsSameSurface(int2 previousPixel, uint packedGuide, bool moves, float3 position, float3 normal, float viewDepth,
    float viewDistance)
{
    float3 previousNormal;
    float previousDepth;
    UnpackHistoryGuide(packedGuide, previousNormal, previousDepth);
    if (packedGuide == 0u || dot(previousNormal, normal) < kNormalTolerance)
    {
        return false;
    }
    if (moves)
    {
        return abs(previousDepth - viewDepth) <= kMovingDepthTolerance * viewDepth;
    }
    const float3 previousPosition = gPrevViewPosition + (gPrevRayOrigin + gPrevRayStepX * float(previousPixel.x)
        + gPrevRayStepY * float(previousPixel.y)) * previousDepth;
    return abs(dot(previousPosition - position, normal)) <= kPlaneTolerance * viewDistance;
}

/// @brief 前のフレームの同じ所を、2x2 の線形補間で読む（同じ面の画素だけを使う）
HistorySample LoadHistory(uint2 pixel, float4 motion, float3 position, float3 normal, float viewDepth, float viewDistance)
{
    HistorySample result = (HistorySample)0;
    const float2 previous = PreviousPixel(pixel, motion.xy);
    const int2 base = int2(floor(previous));
    const float2 blend = previous - float2(base);
    float weights[4];
    float weightSum = 0.0f;
    int i;
    [unroll]
    for (i = 0; i < 4; ++i)
    {
        const int2 tap = base + int2(i & 1, i >> 1);
        const float weight = ((i & 1) != 0 ? blend.x : 1.0f - blend.x) * ((i >> 1) != 0 ? blend.y : 1.0f - blend.y);
        weights[i] = 0.0f;
        [branch]
        if (weight > 0.001f && all(tap >= 0) && all(tap < int2(gWidth, gHeight))
            && IsSameSurface(tap, gPreviousGuide.Load(int3(tap, 0)), motion.a > 0.5f, position, normal, viewDepth, viewDistance))
        {
            weights[i] = weight;
        }
        weightSum += weights[i];
    }
    result.valid = weightSum > 0.01f;
    if (weightSum > 0.995f)
    {
        const float2 uv = (previous + 0.5f) / float2(gWidth, gHeight);
        result.diffuse = gPreviousDiffuse.SampleLevel(gSampler, uv, 0.0f);
        result.specular = gPreviousSpecular.SampleLevel(gSampler, uv, 0.0f);
        result.deviation = gPreviousDeviation.SampleLevel(gSampler, uv, 0.0f);
    }
    else if (result.valid)
    {
        for (i = 0; i < 4; ++i)
        {
            const int3 tap = int3(base + int2(i & 1, i >> 1), 0);
            const float weight = weights[i] / weightSum;
            if (weight > 0.0f)
            {
                result.diffuse += gPreviousDiffuse.Load(tap) * weight;
                result.specular += gPreviousSpecular.Load(tap) * weight;
                result.deviation += gPreviousDeviation.Load(tap) * weight;
            }
        }
    }
    return result;
}

/// @brief まわりの画素の平均とばらつき
struct Neighborhood
{
    float3 mean;          // 今フレームの色（YCoCg）
    float3 deviation;
    float fastMean;       // 直近の数フレームの明るさ
    float fastDeviation;
};

/// @brief 足し込んだ値から、平均とばらつきを求める
Neighborhood ResolveNeighborhood(float3 sum, float3 squareSum, float fastSum, float fastSquareSum, float count)
{
    const float scale = 1.0f / max(count, 1.0f);
    Neighborhood result;
    result.mean = sum * scale;
    result.deviation = sqrt(max(squareSum * scale - result.mean * result.mean, 0.0f));
    result.fastMean = fastSum * scale;
    result.fastDeviation = sqrt(max(fastSquareSum * scale - result.fastMean * result.fastMean, 0.0f));
    return result;
}

/// @brief まわりの 9 画素から、拡散とつやの平均とばらつきを求める
void MeasureNeighborhoods(uint2 pixel, int2 previousOffset, bool valid, out Neighborhood diffuse, out Neighborhood specular)
{
    // となりの画素は同じくじの結果を使っていることが多いので、1 画素おきに読む
    float3 sums[2] = { 0.0f.xxx, 0.0f.xxx };
    float3 squareSums[2] = { 0.0f.xxx, 0.0f.xxx };
    float2 fastSum = 0.0f.xx;
    float2 fastSquareSum = 0.0f.xx;
    float count = 0.0f;
    [unroll]
    for (int i = 0; i < 9; ++i)
    {
        const int2 neighbor = clamp(int2(pixel) + (int2(i % 3, i / 3) - 1) * 2, int2(0, 0), int2(gWidth, gHeight) - 1);
        const float4 diffuseValue = gDiffuse.Load(int3(neighbor, 0));
        const float weight = diffuseValue.a > 0.0f ? 1.0f : 0.0f;
        const float3 diffuseColor = RGBToYCoCg(diffuseValue.rgb) * weight;
        const float3 specularColor = RGBToYCoCg(gSpecular.Load(int3(neighbor, 0)).rgb) * weight;
        const float2 current = float2(diffuseColor.x, specularColor.x);
        const float2 fast = valid
            ? lerp(gPreviousDeviation.Load(int3(neighbor + previousOffset, 0)).zw * weight, current, kFastBlend) : current;
        sums[0] += diffuseColor;
        sums[1] += specularColor;
        squareSums[0] += diffuseColor * diffuseColor;
        squareSums[1] += specularColor * specularColor;
        fastSum += fast;
        fastSquareSum += fast * fast;
        count += weight;
    }
    diffuse = ResolveNeighborhood(sums[0], squareSums[0], fastSum.x, fastSquareSum.x, count);
    specular = ResolveNeighborhood(sums[1], squareSums[1], fastSum.y, fastSquareSum.y, count);
}

/// @brief 混ぜた結果
struct BlendResult
{
    float4 color;      // rgb = 明るさ / a = 重ねた数
    float deviation;   // 1 フレームぶんの明るさのばらつき
    float fast;        // 直近の数フレームの明るさ
};

/// @brief 1 枚ぶんを前のフレームと混ぜる
/// @param current rgb = 今フレームの明るさ / a = 重み（1 = 1 フレームぶん）
/// @param previousDeviation 前のフレームまでの、1 フレームぶんの明るさのばらつき
/// @param previousFast 前のフレームまでの短い平均
BlendResult Blend(float4 current, Neighborhood around, float4 previous, float previousDeviation, float previousFast,
    bool valid, float maxFrames, float random)
{
    BlendResult result;
    const float3 currentColor = RGBToYCoCg(current.rgb);
    if (!valid || previous.a <= 0.0f)
    {
        result.color = current;
        result.deviation = around.deviation.x;
        result.fast = currentColor.x;
        return result;
    }
    result.fast = lerp(previousFast, currentColor.x, kFastBlend);

    // 色は今フレームのまわりの範囲に、明るさは短い平均のまわりの範囲に収める
    const float3 history = RGBToYCoCg(previous.rgb);
    const float3 colorExtent = around.deviation * kColorClampScale.x + abs(around.mean.x) * kColorClampScale.y;
    const float extent = around.fastDeviation * kClampScale.x + abs(around.fastMean) * kClampScale.y + 0.03f * gMinLightWeight;
    float3 clipped;
    clipped.x = clamp(history.x, around.fastMean - extent, around.fastMean + extent);
    clipped.yz = clamp(history.yz, around.mean.yz - colorExtent.yz, around.mean.yz + colorExtent.yz);
    const float excess = abs(history.x - clipped.x) / extent;
    const float frames = min(previous.a * saturate(1.0f - 0.5f * excess) + current.a, maxFrames);

    // 混ぜる前の値と今の値の差から、1 フレームぶんのばらつきを更新する
    const float change = currentColor.x - clipped.x;
    const float deviationFrames = min(frames, kDeviationMaxFrames);
    const float variance = lerp(
        previousDeviation * previousDeviation, change * change, saturate(current.a / deviationFrames));
    result.deviation = frames < 4.0f ? max(around.deviation.x, sqrt(variance)) : sqrt(variance);

    const float3 color = YCoCgToRGB(lerp(clipped, currentColor, saturate(current.a / frames)));
    result.color = float4(StochasticRoundToHalf(color, random), frames);
    return result;
}

[numthreads(8, 8, 1)]
void main(uint3 groupId : SV_GroupID, uint3 groupThreadId : SV_GroupThreadID)
{
    uint2 pixel;
    if (!GetLitTilePixel(gTiles, groupId.xy, groupThreadId.xy, pixel))
    {
        return;
    }
    const float4 diffuse = gDiffuse.Load(int3(pixel, 0));
    const float4 specular = gSpecular.Load(int3(pixel, 0));
    if (diffuse.a <= 0.0f)
    {
        gDiffuseHistory[pixel] = 0.0f.xxxx;
        gSpecularHistory[pixel] = 0.0f.xxxx;
        gDeviation[pixel] = 0.0f.xxxx;
        gHistoryGuide[pixel] = 0u;
        return;
    }

    const float4 normalRoughness = gNormalRoughness.Load(int3(pixel, 0));
    const float3 normal = DecodeSurfaceNormal(normalRoughness);
    const float viewDepth = LinearizeViewDepth(gSceneDepth.Load(int3(pixel, 0)), gProjectionZW);
    const float3 viewVector = ManyLightsViewRay(float2(pixel)) * viewDepth;
    const float viewDistance = max(length(viewVector), 1.0e-4f);
    gHistoryGuide[pixel] = PackHistoryGuide(normal, viewDepth);

    HistorySample history = (HistorySample)0;
    int2 previousOffset = int2(0, 0);
    if (gHistoryValid != 0u)
    {
        const float4 motion = gGBufferMotion.Load(int3(pixel, 0));
        previousOffset = int2(round(PreviousPixel(pixel, motion.xy))) - int2(pixel);
        history = LoadHistory(pixel, motion, gViewPosition + viewVector, normal, viewDepth, viewDistance);
    }

    // つやの像は面の模様と一緒には動かないので、カメラが動く間は、像が流れて見えない数までにする
    const float alpha = max(normalRoughness.a * normalRoughness.a, 0.01f);
    const float moved = gDiffuseRest.Load(int3(pixel / gSampleScale, 0)).a;
    const float maxFrames = lerp(gMaxHistoryFrames, min(kMovedMaxFrames, gMaxHistoryFrames), saturate(moved * 2.0f));
    const float specularMaxFrames = clamp(
        kSpecularDrift * alpha * viewDistance / max(gCameraMove, 1.0e-6f), min(2.0f, maxFrames), maxFrames);

    const uint random = PcgHash(pixel.x * 73856093u ^ pixel.y * 19349663u ^ gFrameIndex * 83492791u);
    Neighborhood diffuseAround, specularAround;
    MeasureNeighborhoods(pixel, previousOffset, history.valid, diffuseAround, specularAround);
    const BlendResult diffuseResult = Blend(diffuse, diffuseAround, history.diffuse,
        history.deviation.x, history.deviation.z, history.valid, maxFrames, UintToUnitFloat(random));
    const BlendResult specularResult = Blend(specular, specularAround, history.specular,
        history.deviation.y, history.deviation.w, history.valid, specularMaxFrames, UintToUnitFloat(PcgHash(random)));
    gDiffuseHistory[pixel] = diffuseResult.color;
    gSpecularHistory[pixel] = specularResult.color;
    gDeviation[pixel] = clamp(float4(diffuseResult.deviation, specularResult.deviation, diffuseResult.fast,
        specularResult.fast), -65000.0f, 65000.0f);
}
