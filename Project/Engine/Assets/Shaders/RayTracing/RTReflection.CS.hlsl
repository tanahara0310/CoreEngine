// ============================================================
// 物の映り込み（レイトレーシング反射）：画素に写っている面から反射の向きへレイを撃つ
// 1 スレッド = 仕分けの一覧の 1 画素・レイ 1 本。向きは面の粗さに合わせて散らす。
// 当たった面は DeferredLighting と同じ式で照らす。
// 何にも当たらなかったレイは空の画像の色（空が無ければ背景色）を返す。
// 出力 = (面に入ってくる光の明るさ, 当たった距離) と、撃った向き。
// ============================================================

#include "../Include/Common/Octahedral.hlsli"
#include "../Include/Common/Sampling.hlsli"
#include "../Include/RayTracing/RTReflectionCommon.hlsli"
#include "../Include/RayTracing/RTReflectionRay.hlsli"

RaytracingAccelerationStructure gScene : register(t0);
Texture2D<float> gSceneDepth : register(t1);
Texture2D<float4> gNormalRoughness : register(t2);
StructuredBuffer<uint> gReflectionRays : register(t3); // [0] = 数 / [1] から後ろ = 撃つ画素
RWTexture2D<float4> gReflectionTrace : register(u0);
RWTexture2D<float2> gReflectionDirection : register(u1);

/// @brief D24_UNORM の深度の 1 コード
static const float kDepthQuantum = 1.0f / 16777216.0f;
/// @brief レイの始点を面から離す距離の下限 [m]
static const float kMinOriginBias = 0.002f;
/// @brief 乱数の列を 1 フレームごとに進める数
static const uint kNoiseFrameStride = 288u;
/// @brief 影のレイの乱数と重ならないようにする、列の番号の印
static const uint kWhiteNoiseSequence = 0x5bd1e995u;

/// @brief この定数のライトの配列
RTLocalLightTables GetLocalLightTables()
{
    RTLocalLightTables tables;
    tables.pointLightsIndex = gPointLightsIndex;
    tables.spotLightsIndex = gSpotLightsIndex;
    tables.areaLightsIndex = gAreaLightsIndex;
    tables.pointLightCount = gPointLightCount;
    tables.spotLightCount = gSpotLightCount;
    tables.areaLightCount = gAreaLightCount;
    tables.pointSpotShadowMask = gPointSpotShadowMask;
    tables.areaShadowMask = gAreaShadowMask;
    return tables;
}

/// @brief 面の粗さに合わせて散らした反射の向き
float3 SampleReflectionDirection(uint2 pixel, float3 N, float3 V, float alpha)
{
    float3 tangent;
    float3 bitangent;
    BuildOrthonormalBasis(N, tangent, bitangent);
    const float3 localView = normalize(float3(dot(V, tangent), dot(V, bitangent), max(dot(V, N), 1.0e-3f)));

    // 画面の近くの画素どうしと、前後のフレームどうしで、違う向きを選ぶ
    const uint2 fixedPoint = gWhiteNoise != 0
        ? WhiteNoiseFixed(pixel, gFrameIndex ^ kWhiteNoiseSequence)
        : R2SequenceFixed(HilbertIndex64(pixel) + kNoiseFrameStride * (gFrameIndex & 63u));
    const float2 xi = float2(fixedPoint) * (1.0f / 4294967296.0f);
    const float3 local = SampleGGXBoundedVNDF(localView, alpha, xi);
    return normalize(tangent * local.x + bitangent * local.y + N * local.z);
}

[numthreads(kReflectionRaysPerGroup, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint groupIndex : SV_GroupIndex)
{
    const uint index = (groupId.y * kReflectionGroupsPerRow + groupId.x) * kReflectionRaysPerGroup + groupIndex;
    if (index >= gReflectionRays[0])
    {
        return;
    }
    const uint2 pixel = UnpackPixel(gReflectionRays[1 + index]);

    const float ndcDepth = gSceneDepth.Load(int3(pixel, 0));
    const float4 normalRoughness = gNormalRoughness.Load(int3(pixel, 0));
    const float roughness = saturate(normalRoughness.a);
    // 2x2 の代表が撃つレイは、その 2x2 のどの画素を選んでも記録する
    const bool sharesRay = roughness >= gHalfRateRoughness && all(SharedRayPixel(pixel) == pixel);
    RTRecordBeginPixel(sharesRay ? pixel >> 1 : pixel, sharesRay ? 2u : 1u);
    const float2 ndc = PixelToNDC(pixel);
    const float3 worldPos = ReconstructWorldPosition(ndc, ndcDepth, gInvViewProj);
    const float3 N = DecodeGBufferNormal(normalRoughness);
    const float viewDistance = max(length(gViewPosition - worldPos), 1.0e-4f);
    const float3 V = (gViewPosition - worldPos) / viewDistance;

    // 深度の 1 コードぶんのずれと、1 画素が覆う幅 [m]
    const float depthError = length(
        worldPos - ReconstructWorldPosition(ndc, max(ndcDepth - kDepthQuantum, 0.0f), gInvViewProj));
    const float pixelFootprint = length(
        ReconstructWorldPosition(ndc + float2(2.0f / float(gWidth), 0.0f), ndcDepth, gInvViewProj) - worldPos);

    // 面の下へ潜る向きは、面に沿う所まで起こす
    const float normalTolerance = 0.002f + 2.0f * depthError / max(pixelFootprint, 1.0e-6f);
    const float3 faceNormal = ReconstructFaceNormal(gSceneDepth, int2(pixel), ndcDepth, worldPos, N, V,
        normalTolerance, float2(gWidth, gHeight), gInvViewProj);
    const float alpha = roughness * roughness;
    const float3 direction = LiftAboveFace(SampleReflectionDirection(pixel, N, V, alpha), faceNormal);

    RayDesc ray;
    ray.Origin = worldPos + faceNormal * max(kMinOriginBias, depthError * 4.0f);
    ray.Direction = direction;
    ray.TMin = 0.0f;
    ray.TMax = gMaxRayDistance;

    // 1 画素の視線の広がりと、粗さによる広がりのうちレイ 1 本の受け持ちを、映った先の画像の細かさの選択に使う
    const float coneSpread = pixelFootprint / viewDistance + 2.0f * alpha * kRayLobeShare;
    const uint seed = PcgHash(pixel.x * 73856093u ^ pixel.y * 19349663u ^ gFrameIndex * 83492791u);
    const RTReflectionRayResult result = TraceReflectionRay(gScene, GetLocalLightTables(), ray, roughness,
        pixelFootprint, coneSpread, gBackgroundColor.rgb, true, seed);
    gReflectionTrace[pixel] = float4(
        result.radiance / ReflectionKeepRate(roughness), EncodeHitDistance(result.hitDistance, result.movingHit));
    gReflectionDirection[pixel] = OctahedralEncode(ray.Direction);
}
