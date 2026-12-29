// ============================================================
// 雨の濡れと水たまり：雨が当たる面の材質（G バッファ）を書き換える
// 深度から面の位置と向きを求め、雨の地図で屋根の下を除いて、色を暗くして粗さを下げる。
// 平らな所とくぼみには、水平でなめらかな水の面を作る。
// 降っている間は、水たまりに波紋を広げ、壁に水を流す。
// ============================================================

#include "../Include/Common/ColorSpace.hlsli"
#include "../Include/Common/SurfaceMarks.hlsli"
#include "../Include/Lighting/WetSurface.hlsli"
#include "../Include/Rain/RainMapView.hlsli"
#include "../Include/Rain/RainMaterial.hlsli"
#include "../Include/Rain/RainPuddleVolume.hlsli"
#include "../Include/Rain/RainRippleCommon.hlsli"
#include "../Include/Rain/RainWallFlow.hlsli"

// CPU 側 Graphics/Rain/RainGpuTypes.h の SurfaceConstants と一致させること
cbuffer RainSurfaceConstants : register(b0)
{
    float3 gRayOrigin;      // 左上の画素を通る視線（奥行き 1m まで）
    uint gWidth;            // 画面の幅
    float3 gRayStepX;       // 右へ 1 画素進んだときの視線の変わり方
    uint gHeight;           // 画面の高さ
    float3 gRayStepY;       // 下へ 1 画素進んだときの視線の変わり方
    float gWetness;         // 面の濡れ [0,1]
    float3 gCameraPosition;
    float gWetRoughness;    // 濡れきった面の粗さの上限
    float2 gProjectionZW;   // 深度をカメラからの奥行きへ直す値（proj._33, proj._43）
    float gWetAlbedoScale;  // いちばんしみ込む面が濡れきったときに、色へ掛ける倍率
    uint gWaterEnabled;     // 1 = 水面がある
    float4 gWaterRegion;    // 水面の範囲（xy = 中心の XZ・zw = 半分の広さ）[m]
    float gWaterHeight;     // 静かなときの水面の高さ [m]
    uint gDebugView;        // 確かめの表示（1 = 雨が当たる所・2 = 水たまり・3 = 地面の形）
    float gPuddleShare;     // 平らな地面のうち、水たまりになる広さの割合 [0,1]
    float gPuddleSize;      // 水たまりの大きさの目安 [m]
    float gPuddleRoughness; // 水たまりの粗さ
    uint gPuddleVolumeCount; // 水たまりの範囲の数
    float gAmount;          // 雨の強さ [0,1]
    float gTime;            // 時刻 [秒]
};

ConstantBuffer<WetSurfaceConstants> gWetSurface : register(b1);
ConstantBuffer<RainMapView> gRainMapView : register(b2);
Texture2D<float> gSceneDepth : register(t0);
Texture2D<float4> gMotionVector : register(t1);
Texture2D<float4> gSwashWetness : register(t2);
Texture2D<float> gRainMap : register(t3);
Texture2D<float2> gRainGround : register(t4);
StructuredBuffer<PuddleVolume> gPuddleVolumes : register(t5);
Texture2D<float2> gRainRipples : register(t6);
RWTexture2D<float4> gAlbedoAO : register(u0); // rgb は sRGB の値のまま
RWTexture2D<float4> gNormalRoughness : register(u1);
RWTexture2D<float4> gEmissiveMetallic : register(u2);
SamplerState gSampler : register(s0);
SamplerState gRainMapSampler : register(s1);

#include "../Include/Common/SurfaceGeometry.hlsli"
#include "../Include/Lighting/WetSurfacePixel.hlsli"
#include "../Include/Rain/RainExposure.hlsli"
#include "../Include/Rain/RainPuddle.hlsli"

/// @brief 動く物の印（motionVector.a）がこれ以上なら、面の向きによらず一様に濡らす
static const float kMovingObjectMark = 0.5f;
/// @brief 水たまりを作る面の向きの y の下限
static const float kPuddleMinNormalY = 0.97f;
/// @brief 画素の広さ 1m あたり、水たまりの縁を広げる幅
static const float kPuddleSoftnessPerMeter = 0.35f;
static const float kPuddleMaxSoftness = 0.15f;
/// @brief 波紋を消す、カメラからの奥行き [m]（消え始め・消え終わり）
static const float2 kRippleFadeDistance = float2(15.0f, 25.0f);
/// @brief 波紋が見えない遠くで、代わりに上げる水たまりの粗さ
static const float kFarRippleRoughness = 0.06f;
/// @brief 壁の水の筋を消す、画素の広さ [m]（消え始め・消え終わり）
static const float2 kWallFlowFadeFootprint = float2(0.006f, 0.018f);
/// @brief 壁の水の筋が流れる面の向きの y（全部出る・出ない）
static const float2 kWallFlowNormalY = float2(0.35f, 0.6f);
/// @brief 水の筋の粗さ
static const float kWallFlowRoughness = 0.08f;

/// @brief 確かめの表示：雨が当たる所
static const uint kDebugViewExposure = 1;
/// @brief 確かめの表示：水たまりと、まわりの湿った所
static const uint kDebugViewPuddle = 2;
/// @brief 確かめの表示：地面の形
static const uint kDebugViewGround = 3;

/// @brief 画素に水たまりがどれだけあるか
struct PixelPuddle
{
    float coverage; // 水の面の濃さ [0,1]
    float dampness; // まわりの湿り [0,1]
    RainGround ground;
};

/// @brief 水面より下か
bool IsUnderWaterSurface(float3 worldPos)
{
    return gWaterEnabled != 0 && worldPos.y < gWaterHeight
        && all(abs(worldPos.xz - gWaterRegion.xy) <= gWaterRegion.zw);
}

/// @brief 雨の色の倍率を、この後で掛かる水辺の濡れ跡の分だけ割り戻す（濃い方だけが残る）
float ExcludeShoreDarkening(float albedoFactor, float3 worldPos)
{
    const float shoreFactor = ApplyWetDarkening(float3(1.0f, 1.0f, 1.0f), SamplePixelWetness(worldPos).x).x;
    return min(albedoFactor, shoreFactor) / shoreFactor;
}

/// @brief 水たまりを求める
/// @param openSky 雨が当たる割合（屋根の下では水がたまらない）
/// @param footprint 画素の広さ [m]
PixelPuddle ComputePuddle(float3 worldPos, float3 faceNormal, float openSky, float footprint)
{
    PixelPuddle puddle = (PixelPuddle)0;
    if (faceNormal.y < kPuddleMinNormalY)
    {
        return puddle;
    }
    puddle.ground = SampleRainGround(worldPos, SlopeHold(length(faceNormal.xz) / faceNormal.y));
    const float share = gPuddleShare * openSky * puddle.ground.hold * PuddleVolumeScale(worldPos, gPuddleVolumeCount);
    if (share > 0.0f)
    {
        const float level = PuddleLevel(share);
        const float field = PuddleField(worldPos.xz, puddle.ground.basin, gPuddleSize);
        puddle.coverage = PuddleCoverage(field, level, min(footprint * kPuddleSoftnessPerMeter, kPuddleMaxSoftness));
        puddle.dampness = PuddleDampness(field, level);
    }
    return puddle;
}

/// @brief 水たまりの面の向き（波紋で揺れる）と粗さ
float4 PuddleSurface(float3 worldPos, float viewDepth)
{
    const float nearRatio =
        1.0f - smoothstep(kRippleFadeDistance.x, kRippleFadeDistance.y, viewDepth);
    float2 slope = float2(0.0f, 0.0f);
    if (gAmount > 0.0f && nearRatio > 0.0f)
    {
        slope = gRainRipples.SampleLevel(gRainMapSampler, worldPos.xz / kRainRippleTileMeters, 0.0f) * nearRatio;
    }
    return float4(normalize(float3(-slope.x, 1.0f, -slope.y)),
        gPuddleRoughness + kFarRippleRoughness * gAmount * (1.0f - nearRatio));
}

/// @brief 壁を流れる水で、面の向きと粗さを変える
/// @param strength 水の筋の強さ [0,1]
/// @return 水の膜の濃さ [0,1]
float ApplyWallFlow(float3 worldPos, float3 faceNormal, float dryRoughness, float strength, inout float3 normal,
    inout float roughness)
{
    // 壁の向きに近い軸で横の位置を測り、壁に沿って筋がつながるようにする
    const bool facesX = abs(faceNormal.x) > abs(faceNormal.z);
    const WallFlow flow = ComputeWallFlow(facesX ? worldPos.z : worldPos.x, worldPos.y, dryRoughness, gTime, gAmount);
    const float film = flow.film * strength;
    const float3 across = facesX ? float3(0.0f, 0.0f, 1.0f) : float3(1.0f, 0.0f, 0.0f);
    normal = normalize(normal + across * (flow.slope * strength));
    roughness = lerp(roughness, min(roughness, kWallFlowRoughness), film);
    return film;
}

/// @brief 確かめの表示の色（sRGB）
float3 DebugColor(float exposure, PixelPuddle puddle)
{
    if (gDebugView == kDebugViewPuddle)
    {
        return lerp(lerp(float3(0.55f, 0.5f, 0.45f), float3(0.45f, 0.75f, 0.8f), puddle.dampness),
            float3(0.05f, 0.25f, 0.9f), puddle.coverage);
    }
    if (gDebugView == kDebugViewGround)
    {
        const float depth = puddle.ground.basin / kRainGroundBasinScale;
        const float3 shape = depth > 0.0f ? lerp(float3(1.0f, 1.0f, 1.0f), float3(0.0f, 0.2f, 0.9f), depth)
                                          : lerp(float3(1.0f, 1.0f, 1.0f), float3(0.9f, 0.35f, 0.0f), -depth);
        return shape * lerp(0.25f, 1.0f, puddle.ground.hold);
    }
    return lerp(float3(0.9f, 0.15f, 0.1f), float3(0.1f, 0.4f, 0.95f), exposure);
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchThreadId.xy;
    if (any(pixel >= uint2(gWidth, gHeight)))
    {
        return;
    }
    const float ndcDepth = gSceneDepth.Load(int3(pixel, 0));
    if (IsBackgroundDepth(ndcDepth))
    {
        return;
    }
    // 照らさない材質（粗さ 0）と、雨に濡れない材質は変えない
    float4 normalRoughness = gNormalRoughness[pixel];
    const float2 marks = gMotionVector.Load(int3(pixel, 0)).ba;
    if (normalRoughness.a == 0.0f || HasSurfaceMark(marks.x, kSurfaceMarkRejectsRain))
    {
        return;
    }
    const float viewDepth = LinearizeViewDepth(ndcDepth, gProjectionZW);
    const float3 position = PixelViewRay(pixel) * viewDepth;
    const float3 worldPos = gCameraPosition + position;
    if (IsUnderWaterSurface(worldPos))
    {
        return;
    }

    // 動く物は、面の向きを真上と見なす
    float3 faceNormal = float3(0.0f, 1.0f, 0.0f);
    float3 shadingNormal = faceNormal;
    const bool isStaticSurface = marks.y < kMovingObjectMark && !HasSurfaceMark(marks.x, kSurfaceMarkDeforming);
    if (isStaticSurface)
    {
        shadingNormal = normalize(normalRoughness.rgb * 2.0f - 1.0f);
        faceNormal = LoadFaceNormal(int2(pixel), ndcDepth, position, viewDepth, shadingNormal);
    }
    const float openSky = SampleRainExposure(worldPos, faceNormal);
    const float exposure = openSky * RainCatch(faceNormal.y, shadingNormal.y);

    // 水たまりは、動かない不透明な面にだけ作る
    const float metallic = gEmissiveMetallic[pixel].a;
    PixelPuddle puddle = (PixelPuddle)0;
    float wallFlow = 0.0f;
    if (isStaticSurface && metallic >= 0.0f)
    {
        const float pixelMeters = viewDepth * length(gRayStepY);
        const float facing = max(dot(faceNormal, normalize(-position)), 0.05f);
        puddle = ComputePuddle(worldPos, faceNormal, openSky, pixelMeters / facing);
        wallFlow = openSky * (gAmount > 0.0f ? 1.0f : 0.0f)
            * (1.0f - smoothstep(kWallFlowNormalY.x, kWallFlowNormalY.y, abs(faceNormal.y)))
            * (1.0f - smoothstep(kWallFlowFadeFootprint.x, kWallFlowFadeFootprint.y, pixelMeters));
    }
    if (gDebugView != 0)
    {
        gAlbedoAO[pixel] = float4(DebugColor(exposure, puddle), 1.0f);
        return;
    }
    float wetness = max(gWetness * exposure, puddle.dampness);
    float roughness = WetRoughness(normalRoughness.a, wetness, gWetRoughness);
    if (wallFlow > 0.0f)
    {
        wetness = max(wetness,
            ApplyWallFlow(worldPos, faceNormal, normalRoughness.a, wallFlow, shadingNormal, roughness));
    }
    if (wetness <= 0.0f)
    {
        return;
    }

    // 透ける面（金属度が負）は色を変えない
    if (metallic >= 0.0f)
    {
        const float albedoFactor = ExcludeShoreDarkening(
            WetAlbedoFactor(normalRoughness.a, metallic, wetness, gWetAlbedoScale), worldPos);
        if (albedoFactor < 1.0f)
        {
            const float4 albedoAO = gAlbedoAO[pixel];
            gAlbedoAO[pixel] = float4(LinearToSRGB(SRGBToLinear(albedoAO.rgb) * albedoFactor), albedoAO.a);
        }
    }
    normalRoughness.a = roughness;
    if (puddle.coverage > 0.0f)
    {
        // 水の面は水平でなめらか。縁は水が浅いので、下の面の凹凸が残る
        const float4 surface = PuddleSurface(worldPos, viewDepth);
        shadingNormal = normalize(lerp(shadingNormal, surface.xyz, puddle.coverage));
        normalRoughness.a = lerp(roughness, surface.w, puddle.coverage);
    }
    if (puddle.coverage > 0.0f || wallFlow > 0.0f)
    {
        normalRoughness.rgb = shadingNormal * 0.5f + 0.5f;
    }
    gNormalRoughness[pixel] = normalRoughness;
}
