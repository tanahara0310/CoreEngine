// ============================================================
// 物の映り込み（レイトレーシング反射）：画素に写っている面から反射の向きへレイを撃つ
// 1 スレッド = 仕分けの一覧の 1 画素・レイ 1 本。向きは面の粗さに合わせて散らす。
// 当たった面は DeferredLighting と同じ式で照らす。
// 何にも当たらなかったレイは空の画像の色（空が無ければ背景色）を返す。
// 出力 = (面に入ってくる光の明るさ, 当たった距離) と、撃った向き。
// ============================================================

#include "../Include/Common/Octahedral.hlsli"
#include "../Include/Common/Sampling.hlsli"
#include "../Include/RayTracing/RTHitLocalLights.hlsli"
#include "../Include/RayTracing/RTHitShading.hlsli"
#include "../Include/RayTracing/RTReflectionCommon.hlsli"
#include "../Include/RayTracing/RTTrace.hlsli"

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
/// @brief レイが面から起きる量の下限（面の向きとの内積）
static const float kMinRise = 0.001f;
/// @brief レイの長さのうち、当たった物を空の色へ溶かし始める割合
static const float kDistanceFadeStart = 0.8f;
/// @brief 出力に書く明るさの上限（半精度に収める）
static const float kMaxRadiance = 65000.0f;
/// @brief レイ 1 本が受け持つ広がり（反射した光の広がりに対する割合）
static const float kRayLobeShare = 0.25f;
/// @brief 映った物のてかりを広げる粗さ（映す面の粗さに対する倍率）
static const float kHighlightWidening = 2.0f;
/// @brief これより粗さの小さい面では、明るいライトを必ず照らす
static const float kMirrorRoughness = 0.1f;
/// @brief 乱数の列を 1 フレームごとに進める数
static const uint kNoiseFrameStride = 288u;

/// @brief 画素から axis の向きへ 1 画素進んだときの、面の上の移動量
/// @details 前後の画素のうち、深度の近い方で測る（物の縁をまたがない）
float3 SurfaceStep(uint2 pixel, int2 axis, float ndcDepth, float3 worldPos)
{
    const int2 center = int2(pixel);
    const int2 forward = min(center + axis, int2(gWidth, gHeight) - 1);
    const int2 backward = max(center - axis, int2(0, 0));
    const float forwardDepth = gSceneDepth.Load(int3(forward, 0));
    const float backwardDepth = gSceneDepth.Load(int3(backward, 0));
    const bool hasForward = any(forward != center);
    const bool hasBackward = any(backward != center);
    if (hasForward && (!hasBackward || abs(forwardDepth - ndcDepth) <= abs(backwardDepth - ndcDepth)))
    {
        return PixelWorldPosition(uint2(forward), forwardDepth) - worldPos;
    }
    return worldPos - PixelWorldPosition(uint2(backward), backwardDepth);
}

/// @brief 画素に写っている三角形の面の向き（カメラの側を向く）を深度から求める
/// @param normal    G バッファの法線
/// @param toViewer  面からカメラへの向き
/// @param tolerance 法線との差がこの角度 [rad] より小さければ、法線をそのまま返す（深度の細かさで決まる誤差）
float3 ReconstructFaceNormal(
    uint2 pixel, float ndcDepth, float3 worldPos, float3 normal, float3 toViewer, float tolerance)
{
    const float3 stepX = SurfaceStep(pixel, int2(1, 0), ndcDepth, worldPos);
    const float3 stepY = SurfaceStep(pixel, int2(0, 1), ndcDepth, worldPos);
    float3 faceNormal = cross(stepX, stepY);
    const float length2 = dot(faceNormal, faceNormal);
    if (length2 <= 1.0e-20f)
    {
        return normal;
    }
    faceNormal *= rsqrt(length2);
    faceNormal = (dot(faceNormal, toViewer) < 0.0f) ? -faceNormal : faceNormal;
    return (dot(faceNormal, normal) > cos(min(tolerance, 1.5f))) ? normal : faceNormal;
}

/// @brief 向き direction から届く空の明るさ（サーフェス光単位）
/// @param roughness レイ 1 本が受け持つ広がりに当たる粗さ（空の画像のぼけに使う）
float3 EnvironmentRadiance(float3 direction, float roughness)
{
    if (gSkyAmbientEnabled == 0)
    {
        return gBackgroundColor.rgb;
    }
    if (gSkySpecularEnabled != 0)
    {
        TextureCube<float4> skySpecularMap = ResourceDescriptorHeap[gSkySpecularMapIndex];
        return skySpecularMap.SampleLevel(
            gLinearWrap, direction, roughness * (kRTHitSkySpecularMipCount - 1.0f)).rgb * gSkyAmbientScale;
    }
    StructuredBuffer<float4> skyIrradianceSH = ResourceDescriptorHeap[gSkyIrradianceSHIndex];
    return EvaluateSkyRadianceSH9(skyIrradianceSH, direction) * gSkyAmbientScale;
}

/// @brief 当たった面にメインライトが届くか（1 = 届く / 0 = 遮られる）
float MainLightVisibility(RTHitSurface surface, float hitT, float coneWidth)
{
    if (gDirectionalLightCount == 0 || !surface.lit)
    {
        return 1.0f;
    }
    StructuredBuffer<DirectionalLightData> lights = ResourceDescriptorHeap[gDirectionalLightsIndex];
    const DirectionalLightData light = lights[0];
    const float3 toLight = normalize(-light.direction);
    if (!light.enabled)
    {
        return 1.0f;
    }
    // 空の光で照らすシーンでは、光に背を向けた面の日向率は色に効かない
    if (gSkyAmbientEnabled != 0 && dot(surface.normal, toLight) <= 0.0f)
    {
        return 1.0f;
    }
    RayDesc ray;
    ray.Origin = surface.position + surface.normal * max(0.02f, hitT * 1.0e-4f);
    ray.Direction = toLight;
    ray.TMin = 0.001f;
    ray.TMax = gMaxRayDistance;
    return TraceRTOcclusion(gScene, GetHitShadingTables(), ray, kRTInstanceMaskShadowCaster, coneWidth, 0.0f)
        ? 0.0f : 1.0f;
}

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
    const uint index = HilbertIndex64(pixel) + kNoiseFrameStride * (gFrameIndex & 63u);
    const float2 xi = float2(R2SequenceFixed(index)) * (1.0f / 4294967296.0f);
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
    const float3 faceNormal = ReconstructFaceNormal(pixel, ndcDepth, worldPos, N, V, normalTolerance);
    const float alpha = roughness * roughness;
    float3 direction = SampleReflectionDirection(pixel, N, V, alpha);
    const float rise = dot(direction, faceNormal);
    if (rise < kMinRise)
    {
        direction = normalize(direction + faceNormal * (kMinRise - rise));
    }

    RayDesc ray;
    ray.Origin = worldPos + faceNormal * max(kMinOriginBias, depthError * 4.0f);
    ray.Direction = direction;
    ray.TMin = 0.0f;
    ray.TMax = gMaxRayDistance;

    // 1 画素の視線の広がりと、粗さによる広がりのうちレイ 1 本の受け持ちを、映った先の画像の細かさの選択に使う
    const float coneSpread = pixelFootprint / viewDistance + 2.0f * alpha * kRayLobeShare;
    const RTTraceHit hit = TraceRTClosestHit(
        gScene, GetHitShadingTables(), ray, kRTInstanceMaskReflected, pixelFootprint, coneSpread);

    float3 radiance = float3(0.0f, 0.0f, 0.0f);
    float environmentWeight = 1.0f;
    float hitDistance = gMaxRayDistance;
    bool movingHit = false;
    if (hit.hit)
    {
        const float coneWidth = pixelFootprint + coneSpread * hit.hitT;
        RTHitSurface surface = FetchHitSurface(hit.primitive, ray.Direction, coneWidth);
        // 映った物のライトのてかりを、映す面の粗さに合わせて広げる
        surface.roughness = max(surface.roughness, min(roughness * kHighlightWidening, 1.0f));
        radiance = ShadeHitSurface(
            surface, -ray.Direction, MainLightVisibility(surface, hit.hitT, coneWidth), AboveWaterLighting());
        const uint seed = PcgHash(pixel.x * 73856093u ^ pixel.y * 19349663u ^ gFrameIndex * 83492791u);
        radiance += ShadeHitLocalLights(gScene, GetLocalLightTables(), surface, -ray.Direction, hit.hitT, coneWidth,
            roughness < kMirrorRoughness, seed);
        // レイの長さの終わりに近い当たりは空の色へ溶かす
        environmentWeight = smoothstep(gMaxRayDistance * kDistanceFadeStart, gMaxRayDistance, hit.hitT);
        hitDistance = hit.hitT;
        movingHit = surface.moving || IsRTHitMoving(GetHitShadingTables(), hit.primitive);
    }
    if (environmentWeight > 0.0f)
    {
        radiance = lerp(radiance, EnvironmentRadiance(ray.Direction, roughness * sqrt(kRayLobeShare)), environmentWeight);
    }
    gReflectionTrace[pixel] = float4(clamp(radiance, 0.0f, kMaxRadiance), EncodeHitDistance(hitDistance, movingHit));
    gReflectionDirection[pixel] = OctahedralEncode(ray.Direction);
}
