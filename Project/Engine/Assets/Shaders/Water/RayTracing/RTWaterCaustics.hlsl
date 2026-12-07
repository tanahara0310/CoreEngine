// ============================================================
// DXR 水面コースティクスシェーダー
// 第2段階ではまず受光点ごとの簡易集光量を専用RT出力へ書き出す。
// ============================================================

#include "RTWaterSurfaceCommon.hlsli"
// 水面を通って受光点へ届く日光の計算（RTWaterRefraction と共有）
#include "RTWaterCausticsCommon.hlsli"
#include "../../Include/Common/DepthReconstruction.hlsli"
// 結果の 1 画素が受け持つ画面の画素
#include "../Common/WaterRTResolution.hlsli"
#include "../../Include/RayTracing/RTTrace.hlsli"
#include "ColorSpace.hlsli" // Luminance

RWTexture2D<float4> gCausticsOutput : register(u0);
RaytracingAccelerationStructure gScene : register(t0);
Texture2D<float> gSceneDepth : register(t1); // ワールド座標は深度から復元する
Texture2D<float4> gNormalRoughness : register(t2);
Texture2DArray<float4> gFFTOceanDisplacement : register(t3);
Texture2DArray<float4> gFFTOceanNormal : register(t4);

cbuffer WaterCausticsConstants : register(b0)
{
    float gMaxTraceDistance;
    float gSurfaceBias;
    float gIntensityScale;
    float gRefractiveIndex;
    float3 gLightDirection;
    float gScreenWidth;
    float gScreenHeight;
    float gDebugDisplayScale;
    uint gDebugViewMode;
    // シーンのディレクショナルライトが無効な場合はコースティクスも出さない
    uint gLightEnabled;
    float3 gLightColor;
    float gLightIntensity;
    // 水面メッシュのワールドXZ範囲（WaterCausticsConstants と一致させること）。
    // コースティクスは解析的な無限水面として評価されるため、この矩形でマスクしないと
    // 水域の外（無限床など「水面高さより低い場所すべて」）にも集光模様が漏れる。
    float2 gRegionCenterXZ;
    float2 gRegionHalfExtentXZ;
    // 波長依存の吸収係数 σa [1/m]（RGB）。水面描画（WaterFrameConstants.absorptionCoeff）と同じ値。赤 > 緑 > 青。
    float3 gAbsorptionCoeff;
    uint gRegionValid;
    float4x4 gInvViewProj; // 深度復元用
    // 材質の表（kRTHitNoTexture = アルファを調べず、どの物も不透明として当てる）
    uint gHitInstanceTableIndex;
    uint gHitSubMeshTableIndex;
    uint gCausticsPad0;
    uint gCausticsPad1;
};

static const uint kRTCausticsDebugNone = 0;
static const uint kRTCausticsDebugShallowFade = 1;
static const uint kRTCausticsDebugMatchFactor = 2;
static const uint kRTCausticsDebugAttenuation = 3;
static const uint kRTCausticsDebugReceiverFacing = 4;
static const uint kRTCausticsDebugFinalIntensity = 5;
static const uint kRTCausticsDebugConcentration = 6;

// 失敗理由コード・波面評価は RTWaterSurfaceCommon.hlsli（共通）。

float3 VisualizeScalar(float value)
{
    return VisualizeRTScalar(value, gDebugDisplayScale);
}

float3 BuildCausticsDebugColor(
    uint debugViewMode,
    float shallowFade,
    float matchFactor,
    float transmittanceLuma, // Beer–Lambert 透過率の輝度
    float receiverFacingFactor,
    float intensity,
    float concentration)
{
    if (debugViewMode == kRTCausticsDebugConcentration)
    {
        return VisualizeScalar(concentration);
    }

    if (debugViewMode == kRTCausticsDebugShallowFade)
    {
        return VisualizeScalar(shallowFade);
    }

    if (debugViewMode == kRTCausticsDebugMatchFactor)
    {
        return VisualizeScalar(matchFactor);
    }

    if (debugViewMode == kRTCausticsDebugAttenuation)
    {
        return VisualizeScalar(transmittanceLuma);
    }

    if (debugViewMode == kRTCausticsDebugReceiverFacing)
    {
        return VisualizeScalar(receiverFacingFactor);
    }

    if (debugViewMode == kRTCausticsDebugFinalIntensity)
    {
        return VisualizeScalar(intensity);
    }

    return 0.0f.xxx;
}

/// @brief 受光点で 1 ピクセルが覆うワールド空間の幅 [m] を返す
/// @param screenUV        受光ピクセル中心の UV
/// @param ndcDepth        受光ピクセルの NDC 深度
/// @param receiverWorldPos 復元済みの受光点ワールド座標
/// @param receiverNormal   受光面のワールド法線
/// @details 同一深度の隣接ピクセルを復元して視線に垂直な断面でのピクセル幅を求め、
///          視線と受光面法線のなす角の余弦で割って受光面に沿った幅へ換算する。
///          かすめ角ほど 1 ピクセルが覆う受光面の範囲は広がる。
float ComputeReceiverFootprintMeters(
    float2 screenUV, float ndcDepth, float3 receiverWorldPos, float3 receiverNormal)
{
    const float perpendicularWidth = ComputePixelPerpendicularWidth(
        screenUV, ndcDepth, float2(gScreenWidth, gScreenHeight), gInvViewProj);

    // ニア平面上の同 UV の点から受光点への向きが、このピクセルの視線方向。
    const float3 nearPoint = ReconstructWorldPosition(ScreenUVToNDC(screenUV), 0.0f, gInvViewProj);
    const float3 toReceiver = receiverWorldPos - nearPoint;
    const float3 viewDir = toReceiver / max(length(toReceiver), 1.0e-4f);

    return ProjectFootprintOntoSurface(perpendicularWidth, viewDir, receiverNormal);
}

/// @brief このシェーダーの定数からコースティクスの計算に使う値を組み立てる
WaterCausticsParams MakeCausticsParams()
{
    WaterCausticsParams params;
    params.lightDirection = gLightDirection;
    params.lightColor = gLightColor;
    params.lightIntensity = gLightIntensity;
    params.intensityScale = gIntensityScale;
    params.refractiveIndex = gRefractiveIndex;
    params.absorption = gAbsorptionCoeff;
    params.surfaceBias = gSurfaceBias;
    params.maxTraceDistance = gMaxTraceDistance;
    params.regionCenterXZ = gRegionCenterXZ;
    params.regionHalfExtentXZ = gRegionHalfExtentXZ;
    params.regionValid = gRegionValid;
    return params;
}

[shader("raygeneration")]
void RTWaterCausticsRayGen()
{
    // 結果の画素（traceCoord）へ、受け持つ画面の画素（pixelCoord）の値を書く
    const uint2 traceCoord = DispatchRaysIndex().xy;
    const uint2 fullSize = uint2(gScreenWidth, gScreenHeight);
    const uint traceScale = GetWaterRTTraceScale(fullSize.x, DispatchRaysDimensions().x);
    const uint2 pixelCoord = WaterRTTraceToFullPixel(traceCoord, traceScale, fullSize);
    RTRecordBeginPixel(traceCoord, traceScale);

    // ライトが無効（消灯）な場合はコースティクスも出さない。
    // 非RT版 WaterCaustics.PS.hlsl の gMainLightEnabled チェックと同じ扱い。
    if (gLightEnabled == 0)
    {
        gCausticsOutput[traceCoord] = 0.0f.xxxx;
        return;
    }

    float ndcDepth = gSceneDepth.Load(int3(pixelCoord, 0));
    if (IsBackgroundDepth(ndcDepth))
    {
        gCausticsOutput[traceCoord] = 0.0f.xxxx;
        return;
    }

    float2 screenUV = (float2(pixelCoord) + 0.5f.xx) / float2(gScreenWidth, gScreenHeight);
    float3 receiverWorldPos = ReconstructWorldPosition(ScreenUVToNDC(screenUV), ndcDepth, gInvViewProj);
    // 水面の届く高さより上の受光点は水に覆われていない
    if (receiverWorldPos.y >= GetDrawnSurfaceTopHeight())
    {
        gCausticsOutput[traceCoord] = 0.0f.xxxx;
        return;
    }
    float3 receiverNormal = normalize(gNormalRoughness.Load(int3(pixelCoord, 0)).xyz * 2.0f - 1.0f);

    // 集光率のヤコビアン差分幅に使う、結果の 1 画素が受光面で覆う幅
    const float receiverFootprintMeters = ComputeReceiverFootprintMeters(
        screenUV, ndcDepth, receiverWorldPos, receiverNormal) * float(traceScale);

    // 水深・被覆率・平らな水面の透過光と、入射点から受光点へのレイ（RTWaterCausticsCommon.hlsli）
    const WaterCausticsParams params = MakeCausticsParams();
    const WaterCausticsPath path = BeginWaterCaustics(
        params, receiverWorldPos, receiverNormal, receiverFootprintMeters,
        gFFTOceanDisplacement, gFFTOceanNormal);
    if (!path.traceRequired)
    {
        gCausticsOutput[traceCoord] = float4(path.baselineRadiance, path.coverage);
        return;
    }

    // 日光が水面から受光点まで届くか（遮る物は影を落とす物。葉などアルファで抜ける所は通す）
    const RTTraceHit occluder = TraceRTClosestHit(
        gScene, MakeRTSceneTables(gHitInstanceTableIndex, gHitSubMeshTableIndex),
        path.ray, kRTInstanceMaskShadowCaster, receiverFootprintMeters, 0.0f);

    const WaterCausticsResult result = FinishWaterCaustics(
        path, params, receiverWorldPos, receiverNormal, receiverFootprintMeters,
        occluder.hit, occluder.hitT,
        gFFTOceanDisplacement, gFFTOceanNormal);

    if (gDebugViewMode != kRTCausticsDebugNone && result.patternEvaluated)
    {
        const float transmittanceLuma = Luminance(result.transmittance);
        const float intensityLuma = Luminance(result.radiance);
        const float3 debugColor = BuildCausticsDebugColor(
            gDebugViewMode,
            1.0f,
            result.matchFactor,
            transmittanceLuma,
            result.geometryFactor,
            intensityLuma,
            result.concentration);
        gCausticsOutput[traceCoord] = float4(debugColor, path.coverage);
        return;
    }

    // α は波込みの水中被覆率（DeferredLighting の直接光置換率）
    gCausticsOutput[traceCoord] = float4(result.radiance, path.coverage);
}
