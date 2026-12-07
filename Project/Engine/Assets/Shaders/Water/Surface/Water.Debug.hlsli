// ============================================================
// 水面デバッグ可視化（Water.PS.hlsl 専用）
// ------------------------------------------------------------
// 本体の合成（main）が求めた値を WaterDebugContext で受け取り、表示モードごとの色にする。
// 表示モードの番号は C++ 側 WaterDebugViewMode と
// kWaterDebugViewModeNames（WaterDebugViewMode.h）に対応させること。
// ============================================================
#ifndef WATER_DEBUG_INCLUDED
#define WATER_DEBUG_INCLUDED

#include "WaterSurfaceResources.hlsli"
#include "WaterVolume.hlsli"     // ResolveWaterTransmissionColor
#include "WaterReflection.hlsli" // SampleGlossyReflectionRGBA

// ============================================================
// デバッグ専用ヘルパー関数（本体からは呼ばれない）
// ============================================================

/// @brief Schlick 近似による Fresnel 係数を計算する
/// @param cosTheta  視線と法線のなす角の余弦（saturate 済み推奨）
/// @param f0        法線入射時の反射率（水面 ≈ 0.02）
float FresnelSchlick(float cosTheta, float f0)
{
    return f0 + (1.0f - f0) * pow(saturate(1.0f - cosTheta), 5.0f);
}

/// @brief 反射テクスチャを 3×3 のテントでならした rgb
float3 SampleGlossyReflection(float2 screenUV, float grazing)
{
    return SampleGlossyReflectionRGBA(screenUV, grazing).rgb;
}

float3 VisualizeDepthValue(float value)
{
    return float3(value, value, value);
}

/// @brief 合成ヤコビアン（全カスケード＋エンベロープ込みの detJ）の可視化
/// @details R: detJ を 0.5 中心にマップ（0.5=無変形 / 白=圧縮 / 黒=引き伸ばし）
///          G: 砕波候補 saturate(1 - detJ)
///          B: 折り返し detJ < 0（波面が自己交差した砕波確定域）
///          泡と同じカスケード重み（gFoamCascadeWeights）で評価する。
float3 VisualizeJacobian(float2 worldXZ)
{
    const float detJ = ComputeFFTCombinedDetJ(
        worldXZ, gFFTOceanJacobian, gSampler, gFoamCascadeWeights, gWaveGroupPhase);

    const float detVisualization = saturate((1.0f - detJ) * 0.5f + 0.5f);
    const float breakingCandidate = saturate(1.0f - detJ);
    const float foldover = detJ < 0.0f ? 1.0f : 0.0f;
    return saturate(float3(detVisualization, breakingCandidate, foldover));
}

float3 VisualizeRTRefractionReason(float reasonCode)
{
    // 緑 = 光路長も色も有効 / 橙 = ヒット済みで光路長のみ有効（色はフォールバック）
    if (reasonCode > 1.0f) return float3(1.0f, 0.5f, 0.0f);
    if (reasonCode >= kRTSuccessRangeMin) return float3(0.0f, 1.0f, 0.0f);

    const float reasonIndex = floor(reasonCode * 255.0f + 0.5f);

    if (reasonIndex == 1.0f) return float3(1.0f, 0.0f, 0.0f);
    if (reasonIndex == 2.0f) return float3(1.0f, 0.5f, 0.0f);
    if (reasonIndex == 3.0f) return float3(1.0f, 1.0f, 0.0f);
    if (reasonIndex == 4.0f) return float3(0.8f, 0.0f, 1.0f);
    if (reasonIndex == 5.0f) return float3(0.0f, 1.0f, 1.0f);
    if (reasonIndex == 6.0f) return float3(0.0f, 0.0f, 1.0f);
    if (reasonIndex == 7.0f) return float3(1.0f, 0.0f, 1.0f);
    if (reasonIndex == 9.0f) return float3(1.0f, 1.0f, 1.0f);

    return float3(0.15f, 0.15f, 0.15f);
}

/// @brief デバッグ表示が参照する、本体の合成過程で求まった値一式
struct WaterDebugContext
{
    float2 screenUV;
    uint2 pixelCoord;

    // 深度・水柱厚さ
    float sceneDepthNDC;
    float waterDepthNDC;
    float sceneDepthView;
    float waterDepthView;
    float waterColumn;
    bool hasValidDepthFade;

    // 合成の各段
    float3 transmittance;
    float3 transmissionColor;
    float3 reflectColor;
    float reflectanceWeight;
    float3 finalWaterComposite;

    // 幾何
    float3 geomNormal;
    float3 viewDir;
    float cosTheta;
    // FFT ヤコビアン可視化（モード 16）用のワールド XZ。
    // ヤコビアンは VS 経由の補間値ではなく、PS が gFFTOceanJacobian を
    // ここから直接サンプルして全カスケード合成で評価する。
    float2 worldXZ;
    // 泡マスク（モード 23）。本体の合成と同じ値（白波・物がかき回した所・岸の泡のいちばん大きいもの）
    float foamMask;
    // 泡の内訳（モード 24）
    float foamWhitecapInstant;
    float foamWhitecapResidue;
    float foamShoreCoverage;
    // 水面の泡と水の中の気泡（モード 27）。気泡の量（白波・物がかき回した所・岸のいちばん大きいもの）
    float foamBubbles;
    // 波紋（モード 25・26）。全部の段の高さの和 [m] と段ごとの傾きの大きさ
    float rippleHeight;
    float3 rippleLevelSlope;
    // 物が起こした水の流れ（モード 28）[m/s]
    float2 foamFlow;
    // 画素の段（モード 29。0 = 岸の格子、k = 輪 k、kWaterMeshLevelCoarse = 粗い格子）
    uint meshLevel;
};

/// @brief 格子の段の色に、段の格子の線を暗く重ねた色
/// @param baseXZ 画素の変位前のワールド XZ [m]
float3 VisualizeMeshLevel(uint meshLevel, float2 baseXZ)
{
    static const float3 kLevelColors[kWaterMeshRingMaxCount + 2] = {
        float3(1.0f, 0.25f, 0.2f),
        float3(1.0f, 0.6f, 0.1f),
        float3(0.95f, 0.9f, 0.2f),
        float3(0.3f, 0.85f, 0.3f),
        float3(0.2f, 0.75f, 0.95f),
        float3(0.3f, 0.35f, 1.0f),
    };
    const uint level = min(meshLevel, kWaterMeshLevelCoarse);
    const float2 cellSize = level < kWaterMeshLevelCoarse
        ? (gShoreMeshCellSize * GetWaterMeshLevelScale(level)).xx
        : gMeshCellSizeXZ;
    const float2 gridCoord = (baseXZ - (level < kWaterMeshLevelCoarse ? 0.0f.xx : gMeshGridOriginXZ)) / cellSize;
    const float2 distanceToLine = abs(frac(gridCoord + 0.5f) - 0.5f) / max(fwidth(gridCoord), 1.0e-6f);
    const float lineWeight = 1.0f - saturate(min(distanceToLine.x, distanceToLine.y));
    return kLevelColors[level] * (1.0f - 0.5f * lineWeight);
}

/// @brief 向きを色相、速さを明るさにした色（速さ 1 m/s で最も明るい）
float3 VisualizeFlow(float2 flow)
{
    const float speed = length(flow);
    if (speed <= 1.0e-4f)
    {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float hue = atan2(flow.y, flow.x) / (2.0f * PI) + 0.5f;
    const float3 rgb = saturate(abs(frac(hue + float3(0.0f, 2.0f / 3.0f, 1.0f / 3.0f)) * 6.0f - 3.0f) - 1.0f);
    return rgb * saturate(speed);
}

/// @brief 現在のデバッグ表示モードに対応する色を返す
/// @return 表示色（アルファは呼び出し側で 1.0 にする）
float3 ResolveWaterDebugColor(WaterDebugContext ctx)
{
    // 1: 生の深度（R=背景 NDC / G=水面 NDC / B=差分、赤=背景が水面より手前）
    if (gDepthDebugViewMode == 1)
    {
        float rawDelta = saturate((ctx.sceneDepthNDC - ctx.waterDepthNDC) * max(gDepthFadeDebugScale, 1.0f));
        if (ctx.sceneDepthNDC <= ctx.waterDepthNDC + 1.0e-5f)
        {
            return float3(1.0f, 0.0f, 0.0f);
        }
        return float3(ctx.sceneDepthNDC, ctx.waterDepthNDC, rawDelta);
    }

    // 2: 線形深度（R=背景 / G=水面 / B=差分）
    if (gDepthDebugViewMode == 2)
    {
        float sceneLinear = saturate(ctx.sceneDepthView / max(gDepthFadeDebugScale, 1.0e-4f));
        float waterLinear = saturate(ctx.waterDepthView / max(gDepthFadeDebugScale, 1.0e-4f));
        return float3(
            sceneLinear,
            waterLinear,
            saturate((ctx.sceneDepthView - ctx.waterDepthView) / max(gDepthFadeDebugScale, 1.0e-4f)));
    }

    // 3: 水柱厚さ（指数マッピング）
    if (gDepthDebugViewMode == 3)
    {
        float debugValue = 1.0f - exp(-ctx.waterColumn * max(gDepthFadeDebugScale, 1.0e-4f));
        return VisualizeDepthValue(debugValue);
    }

    // 4: スクリーン UV
    if (gDepthDebugViewMode == 4)
    {
        return float3(ctx.screenUV, 0.0f);
    }

    // 5: シーンカラー（水面越しの背景として実際に使う色）
    if (gDepthDebugViewMode == 5)
    {
        return ResolveWaterTransmissionColor(SampleRTWaterRefraction(ctx.pixelCoord), ctx.screenUV);
    }

    // 6: 実際に合成へ使われる反射色（グロッシー化・雲合成まで済んだもの）。
    //    生のテクスチャを出すと雲の上書き合成が原因のまだらが映らず切り分けを誤る。
    if (gDepthDebugViewMode == 6)
    {
        return gReflectionEnabled ? ctx.reflectColor : float3(1.0f, 0.0f, 1.0f);
    }

    // 7: 面法線で見たフレネル（スケールと泡の抑制を掛ける前）。合成に使う値はモード 13。
    if (gDepthDebugViewMode == 7)
    {
        float debugCosTheta = saturate(dot(ctx.geomNormal, ctx.viewDir));
        float debugFresnel = FresnelSchlick(debugCosTheta, saturate(gFresnelBaseReflectance));
        return VisualizeDepthValue(debugFresnel);
    }

    // 8: RT 屈折の生の色
    if (gDepthDebugViewMode == 8)
    {
        return SampleRTWaterRefraction(ctx.pixelCoord).rgb;
    }

    // 9: RT 屈折の失敗理由コード
    if (gDepthDebugViewMode == 9)
    {
        return VisualizeRTRefractionReason(SampleRTWaterRefraction(ctx.pixelCoord).a);
    }

    // 10: RT 屈折とスクリーン空間シーン色の差分（成功時）／失敗理由（失敗時）
    if (gDepthDebugViewMode == 10)
    {
        float4 rtRefraction = SampleRTWaterRefraction(ctx.pixelCoord);
        float3 sceneColor = gSceneColor.Sample(gLinearClamp, ctx.screenUV).rgb;
        float rtSuccess = IsRTColorValid(rtRefraction.a);
        return rtSuccess > 0.5f
            ? abs(rtRefraction.rgb - sceneColor) * 4.0f
            : VisualizeRTRefractionReason(rtRefraction.a);
    }

    // 11: 透過光（吸収・散乱適用後）
    if (gDepthDebugViewMode == 11)
    {
        return ctx.transmissionColor;
    }

    // 12: 波長別透過率（無効時はマゼンタ）
    if (gDepthDebugViewMode == 12)
    {
        return ctx.hasValidDepthFade ? saturate(ctx.transmittance) : float3(1.0f, 0.0f, 1.0f);
    }

    // 13: 実際の反射率（フレネル × スケール × 泡の抑制）
    if (gDepthDebugViewMode == 13)
    {
        return VisualizeDepthValue(ctx.reflectanceWeight);
    }

    // 14: 最終合成
    if (gDepthDebugViewMode == 14)
    {
        return ctx.finalWaterComposite;
    }

    // 15: RT 屈折の色取得成否マスク（緑=成功 / 赤=失敗）
    if (gDepthDebugViewMode == 15)
    {
        float rtSuccess = IsRTColorValid(SampleRTWaterRefraction(ctx.pixelCoord).a);
        return lerp(float3(1.0f, 0.0f, 0.0f), float3(0.0f, 1.0f, 0.0f), rtSuccess);
    }

    // 16: FFT ヤコビアン（全カスケード合成 detJ。R=圧縮/引き伸ばし, G=砕波候補, B=折り返し）
    if (gDepthDebugViewMode == 16)
    {
        return VisualizeJacobian(ctx.worldXZ);
    }

    // ---- 17〜19: 反射色の構成要素を単独表示（まだらの切り分け用）----
    // 17: 生の反射テクスチャ（グロッシー化・雲合成なし）。ここに出るなら反射源が原因。
    if (gDepthDebugViewMode == 17)
    {
        if (gReflectionEnabled == 0)
        {
            return float3(1.0f, 0.0f, 1.0f);
        }
        uint reflWidth = 1;
        uint reflHeight = 1;
        gReflectionTexture.GetDimensions(reflWidth, reflHeight);
        uint fullWidth = 1;
        uint fullHeight = 1;
        gSceneDepth.GetDimensions(fullWidth, fullHeight);
        const uint traceScale = GetWaterRTTraceScale(fullWidth, reflWidth);
        const float2 reflectionUV = WaterRTFullToTraceUV(
            ctx.screenUV * float2(fullWidth, fullHeight), traceScale, uint2(reflWidth, reflHeight));
        return gReflectionTexture.Sample(gLinearClamp, reflectionUV).rgb;
    }

    // 18: 雲キューブマップの色。ここに出るならキューブマップの内容が原因。
    if (gDepthDebugViewMode == 18)
    {
        if (gSkyEnvReflectionEnabled == 0)
        {
            return float3(1.0f, 0.0f, 1.0f);
        }
        float3 dbgReflectDir = reflect(-ctx.viewDir, float3(0.0f, 1.0f, 0.0f));
        return gSkyEnvironmentMap.SampleLevel(gLinearClamp, dbgReflectDir, 0.0f).rgb;
    }

    // 19: 雲上書きの実効強度（R=雲の被覆 / G=輝度比減衰後の実効上書き量）
    if (gDepthDebugViewMode == 19)
    {
        if (gSkyEnvReflectionEnabled == 0)
        {
            return float3(1.0f, 0.0f, 1.0f);
        }
        float3 dbgReflectDir = reflect(-ctx.viewDir, float3(0.0f, 1.0f, 0.0f));
        const float kDbgEnvMip = kWaterReflectionMicroRoughness * (kWaterSkyEnvMipCount - 1.0f);
        float4 dbgSkyEnv = gSkyEnvironmentMap.SampleLevel(gLinearClamp, dbgReflectDir, kDbgEnvMip);
        float dbgCloudOpacity = saturate(1.0f - dbgSkyEnv.a);

        float dbgSkyLuma = Luminance(SampleGlossyReflection(ctx.screenUV, 1.0f - ctx.cosTheta));
        float dbgCloudLuma = Luminance(dbgSkyEnv.rgb);
        float dbgDarkRatio = saturate(dbgCloudLuma / max(dbgSkyLuma, 1.0e-5f));
        float dbgOverlayScale = lerp(0.25f, 1.0f, dbgDarkRatio);
        float dbgHorizonFade = smoothstep(0.08f, 0.30f, dbgReflectDir.y);

        return float3(dbgCloudOpacity, dbgCloudOpacity * dbgOverlayScale * dbgHorizonFade, 0.0f);
    }

    // ---- 20〜22: フレネル混合の端点を強制表示（まだらの犯人特定用）----
    // 20/21 のどちらに斑が出るかで、透過側と反射側のどちらが原因かを一意に確定する。
    // 20: reflectanceWeight = 0（純透過）の最終合成
    if (gDepthDebugViewMode == 20)
    {
        return ctx.transmissionColor;
    }

    // 21: reflectanceWeight = 1（純反射）の最終合成
    if (gDepthDebugViewMode == 21)
    {
        return ctx.reflectColor;
    }

    // 22: 反射と透過の輝度差。明るいほど、そこでフレネルが振れると斑が見える。
    if (gDepthDebugViewMode == 22)
    {
        return abs(ctx.reflectColor - ctx.transmissionColor) * 3.0f;
    }

    // 23: FFT 泡マスク（グレースケール）。
    //     本体の合成に使われる値そのもの（不透明度 gFoamOpacity は掛けない生マスク）。
    if (gDepthDebugViewMode == 23)
    {
        return VisualizeDepthValue(ctx.foamMask);
    }

    // 24: 泡の内訳。R = いま砕けている白波・G = 砕けた後に残っている白波と物がかき回した所の泡・B = 岸の泡（被覆率）
    if (gDepthDebugViewMode == 24)
    {
        return float3(ctx.foamWhitecapInstant, ctx.foamWhitecapResidue, ctx.foamShoreCoverage);
    }

    // 25: 波紋の高さ。赤 = 上がった所・青 = 下がった所（±1 cm で最も濃い）
    if (gDepthDebugViewMode == 25)
    {
        const float scaled = ctx.rippleHeight / 0.01f;
        return float3(saturate(scaled), 0.0f, saturate(-scaled));
    }

    // 26: 波紋の段ごとの傾きの大きさ。赤 = 近く（6.25 cm）・緑 = 中（25 cm）・青 = 遠く（1 m）（傾き 0.2 で最も濃い）
    if (gDepthDebugViewMode == 26)
    {
        return saturate(ctx.rippleLevelSlope / 0.2f);
    }

    // 27: 水面の泡と水の中の気泡。白 = 水面の泡の被覆率・青 = 水の中の気泡の量
    if (gDepthDebugViewMode == 27)
    {
        return float3(ctx.foamMask, ctx.foamMask, max(ctx.foamMask, ctx.foamBubbles));
    }

    // 28: 物が起こした水の流れ。向きを色相、速さを明るさで出す（1 m/s で最も明るい）
    if (gDepthDebugViewMode == 28)
    {
        return VisualizeFlow(ctx.foamFlow);
    }

    // 29: 水面メッシュの格子の段。格子の線を暗く重ねる
    if (gDepthDebugViewMode == 29)
    {
        return VisualizeMeshLevel(ctx.meshLevel, ctx.worldXZ);
    }

    // 未知のモード（黄色）
    return float3(1.0f, 1.0f, 0.0f);
}

#endif // WATER_DEBUG_INCLUDED
