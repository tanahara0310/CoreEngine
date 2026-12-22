// ============================================================
// 物の映り込み：残ったざらざらを、向き・奥行き・粗さの近い画素とならして仕上げる
// ならす幅は映り込みのぼけの半径より小さく取り、鏡と物に接している所はならさない。
// 前のフレームと重ねた数が多い画素ほど、ならす幅を狭める。
// 出力 = (面に入ってくる光の明るさ, 空の映り込みを置き換える割合)。撃っていない画素は 0。
// ============================================================

#include "../Include/Common/ColorSpace.hlsli"
#include "../Include/RayTracing/RTReflectionCommon.hlsli"

Texture2D<float4> gReflectionInput : register(t0);    // rgb = 明るさ / a = 重ねた数
Texture2D<float4> gReflectionDistance : register(t1); // a = 当たった距離
Texture2D<float> gSceneDepth : register(t2);
Texture2D<float4> gNormalRoughness : register(t3);
StructuredBuffer<uint> gReflectionTiles : register(t4);
RWTexture2D<float4> gReflectionOutput : register(u0);

/// @brief ならす幅（映り込みのぼけの半径に対する割合）
static const float kSigmaScale = 0.25f;
/// @brief ならす幅の上限 [画素]
static const float kMaxSigma = 1.5f;
/// @brief ならす幅がいちばん狭くなる、重ねた数
static const float kSettledFrames = 12.0f;
/// @brief ならす幅がこれより狭い画素は、となりの 1 画素だけを読む
static const float kNarrowSigma = 0.8f;
/// @brief 重ね終わった画素のならす幅（始めの幅に対する割合）
static const float kSettledSigmaScale = 0.5f;
/// @brief 同じ面とみなす、面の高さの差（カメラからの距離に対する割合）
static const float kPlaneTolerance = 0.003f;

/// @brief これより粗さの小さい面では、動く物がまわりの 1 画素に映っているかも見る
static const float kMirrorRoughness = 0.3f;

/// @brief 動く物が、この画素か、鏡に近い面ではまわりの 1 画素に映っているか
bool ReflectsMovingObject(int2 pixel, float roughness, float encodedDistance)
{
    if (IsMovingHit(encodedDistance) || roughness >= kMirrorRoughness)
    {
        return IsMovingHit(encodedDistance);
    }
    bool moving = false;
    [unroll]
    for (int i = 0; i < 9; ++i)
    {
        const int2 neighbor = clamp(pixel + int2(i % 3, i / 3) - 1, int2(0, 0), int2(gWidth, gHeight) - 1);
        moving = moving || IsMovingHit(gReflectionDistance.Load(int3(neighbor, 0)).a);
    }
    return moving;
}

[numthreads(8, 8, 1)]
void main(uint3 groupId : SV_GroupID, uint3 groupThreadId : SV_GroupThreadID)
{
    uint2 pixel;
    if (!GetReflectionTilePixel(gReflectionTiles, groupId.xy, groupThreadId.xy, pixel))
    {
        return;
    }
    const float4 center = gReflectionInput.Load(int3(pixel, 0));
    const float encodedDistance = gReflectionDistance.Load(int3(pixel, 0)).a;
    if (!HasReflectionRay(encodedDistance))
    {
        gReflectionOutput[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    const float4 normalRoughness = gNormalRoughness.Load(int3(pixel, 0));
    const float roughness = saturate(normalRoughness.a);
    const float alpha = roughness * roughness;
    const float outputWeight = EncodeReflectionWeight(
        ReflectionWeight(roughness), ReflectsMovingObject(int2(pixel), roughness, encodedDistance));
    gReflectionOutput[pixel] = float4(center.rgb, outputWeight);
    if (gDenoise == 0)
    {
        return;
    }

    const float3 N = DecodeGBufferNormal(normalRoughness);
    const float viewDepth = ViewDepth(gSceneDepth.Load(int3(pixel, 0)));
    const float3 viewRay = ViewRay(float2(pixel));
    const float viewDistance = max(length(viewRay) * viewDepth, 1.0e-4f);
    const float hitDistance = DecodeHitDistance(encodedDistance);
    const float settled = saturate((center.a - 1.0f) / (kSettledFrames - 1.0f));
    const float sigma = min(ReflectionBlurRadius(alpha, hitDistance / max(hitDistance + viewDistance, 1.0e-4f)) * kSigmaScale,
        kMaxSigma) * lerp(1.0f, kSettledSigmaScale, settled);
    if (sigma < 0.3f)
    {
        return;
    }

    // 面からの高さ = 奥行き × (視線と法線の内積) - 面の位置。内積は画素の位置の 1 次式になる
    const float planeRay = dot(N, viewRay);
    const float2 planeRayStep = float2(dot(N, gRayStepX), dot(N, gRayStepY));
    const float planePosition = planeRay * viewDepth;

    // 法線の差は、反射した光の広がりの半分まで許す
    const float normalTolerance = max(alpha, 0.01f);
    float3 radianceSum = float3(0.0f, 0.0f, 0.0f);
    float weightSum = 0.0f;
    float brightestNeighbor = 0.0f;
    const int reach = sigma <= kNarrowSigma ? 1 : 2;
    [loop]
    for (int y = -reach; y <= reach; ++y)
    {
        [loop]
        for (int x = -reach; x <= reach; ++x)
        {
            const int2 neighbor = int2(pixel) + int2(x, y);
            if ((x == 0 && y == 0) || any(neighbor < 0) || any(neighbor >= int2(gWidth, gHeight)))
            {
                continue;
            }
            const float4 value = gReflectionInput.Load(int3(neighbor, 0));
            if (value.a <= 0.0f)
            {
                continue;
            }
            const float4 neighborNormalRoughness = gNormalRoughness.Load(int3(neighbor, 0));
            const float height = ViewDepth(gSceneDepth.Load(int3(neighbor, 0)))
                * (planeRay + dot(planeRayStep, float2(x, y))) - planePosition;
            const float normalDifference =
                2.0f * (1.0f - dot(N, DecodeGBufferNormal(neighborNormalRoughness))) / (normalTolerance * normalTolerance);
            const float planeDifference = abs(height) / (kPlaneTolerance * viewDistance);
            const float roughnessDifference = abs(saturate(neighborNormalRoughness.a) - roughness) * 20.0f;
            if (max(abs(x), abs(y)) == 1)
            {
                brightestNeighbor = max(brightestNeighbor, Luminance(value.rgb));
            }
            const float weight = exp(-0.5f * float(x * x + y * y) / (sigma * sigma)
                - normalDifference - planeDifference - roughnessDifference);
            radianceSum += value.rgb * weight;
            weightSum += weight;
        }
    }

    // となりのどれよりも明るい 1 点は、いちばん明るいとなりまで下げる
    const float luminance = Luminance(center.rgb);
    const float scale = (brightestNeighbor > 0.0f && luminance > brightestNeighbor) ? brightestNeighbor / luminance : 1.0f;
    radianceSum += center.rgb * scale;
    weightSum += 1.0f;
    gReflectionOutput[pixel] = float4(radianceSum / weightSum, outputWeight);
}
