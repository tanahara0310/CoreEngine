// ============================================================
// 水面のピクセルシェーダーが読む資源と入力
// ------------------------------------------------------------
// Water.PS.hlsl と、その工程ごとの hlsli（法線・水柱・体積色・泡・反射・波頭の透過・デバッグ表示）が
// それぞれ自分で include する。資源は WaterShaderResourceBinder が差す。
// ============================================================
#ifndef WATER_SURFACE_RESOURCES_INCLUDED
#define WATER_SURFACE_RESOURCES_INCLUDED

// カメラ・材質・平行光源・サンプラ・フォワード PBR・フォグ
#include "Object3dForward.hlsli"
// 大気散乱の空気遠近感（b6 / t22 / t23）
#include "AtmosphereApply.hlsli"
// FFT のカスケード定数・回転写像・波群エンベロープ
#include "../Common/FFTOceanCascade.hlsli"
#include "../Common/WaterVisibleSlope.hlsli"
// RT 屈折のアルファの書き方（RTWaterRefraction.hlsl と共有）
#include "../Common/WaterRefractionEncoding.hlsli"
// RT の結果の 1 画素が受け持つ画面の画素と、画面の画素への引き伸ばしの重み
#include "../Common/WaterRTResolution.hlsli"
#include "ColorSpace.hlsli" // Luminance

// ===== RT 反射（RTWaterReflectionPass の出力）=====
// 水面の画素ごとの反射色。alpha >= 0.5 が成功・< 0.5 がミス（空環境マップへ落とす）。
Texture2D<float4> gReflectionTexture : register(t14);
SamplerState gLinearClamp : register(s2);

// ===== シーンの深度（水柱の厚さを求める）=====
Texture2D<float> gSceneDepth : register(t15);

// ===== シーンの色（水面越しに見える背景）=====
Texture2D<float4> gSceneColor : register(t16);

// ===== RT 屈折（RTWaterRefractionPass の出力）=====
Texture2D<float4> gRTWaterRefractionColor : register(t17);

// ===== FFT の法線（FFTOceanFinalize.CS の出力。カスケードは配列のスライス）=====
Texture2DArray<float4> gFFTOceanNormal : register(t19);

// ===== FFT のヤコビアン（FFTOceanFinalize.CS の出力）=====
// 各スライス = (Jxx, Jzz, Jxy, detJ_cascade)。合成 detJ は ComputeFFTCombinedDetJ で求める。
Texture2DArray<float4> gFFTOceanJacobian : register(t20);

// ===== FFT の蓄積泡（FFTOceanFoamAccumulate.CS の出力。前のフレームで書き終わった側。
//       x = 白波の水面の泡の被覆率・y = 水の中の気泡の量）=====
Texture2DArray<float2> gFFTOceanFoam : register(t21);

// ===== 空の放射照度の SH9 係数（SkyIrradianceSH.CS の出力）=====
// Σ c_i・Y_i(N) が「法線 N に対する空からの放射照度 / π」（DeferredLighting と同じ）。
StructuredBuffer<float4> gWaterSkyIrradianceSH : register(t24);

// ===== プリフィルタ済みの空のキューブマップ（空＋雲）=====
// rgb は空（SkyAtmosphere.PS）と同じ輝度。α は雲の透過率。
TextureCube<float4> gSkyEnvironmentMap : register(t25);

// ===== 水面の日向率（RTWaterReflectionPass の 2 枚目の出力）=====
// 0 = 水より上の遮蔽物の影 / 1 = 日向。gSunVisibilityEnabled が 1 のフレームだけ読む。
Texture2D<float> gWaterSunVisibility : register(t26);

// ===== 海底の高さ（RTWaterSeabedPass の出力。カメラの周りの範囲のワールド Y）=====
// gSeabedEnabled が 1 のフレームだけ読む。
Texture2D<float> gWaterSeabedHeight : register(t27);

// ===== 岸の泡（WaterShoreFoamPass の出力。(被覆率, 寄せ・引きのずれ x, z, 0)）=====
// gShoreFoamEnabled が 1 のフレームだけ読む。
Texture2D<float4> gWaterShoreFoam : register(t28);

// ===== 水の波紋（WaterRipplePropagate.CS の出力。段ごとの (高さ, ∂h/∂x, ∂h/∂z, 0)）=====
// gRippleEnabled が 1 のフレームだけ読む。
Texture2DArray<float4> gWaterRipple : register(t30);

// ===== 物がかき回した所の泡（WaterObjectFoamAdvance.CS の出力）=====
// 泡は (水面の泡 F, 水の中の気泡 B, 模様を動かす速さ vx, vz [m/s])、流れは (ux, uz) [m/s]。
// gObjectFoamEnabled が 1 のフレームだけ読む。
Texture2D<float4> gWaterObjectFoam : register(t31);
Texture2D<float2> gWaterObjectFoamFlow : register(t32);

// ===== 泡の模様の画像（Tools/Water/generate_foam_textures.py が作る。ミップも画像の中）=====
// R = 泡になる順（どのミップも [0,1] に一様）・G = 泡の明るさ。網目は 1 枚 4m 四方、気泡の粒は 1 枚 0.5m 四方。
// gFoamPatternMode が 1 のフレームだけ読む。
Texture2D<float2> gWaterFoamNet : register(t33);
Texture2D<float2> gWaterFoamGrain : register(t34);

struct WaterPSInput
{
    float4 position : SV_POSITION;
    float2 texcoord : TEXCOORD0;
    // 変位前の参照格子座標 x0（描画点は x = x0 + D(x0)）。
    // FFT の変位・法線・ヤコビアン・蓄積泡はすべて x0 の関数なので、カスケードはこの値で引く。
    float2 baseWorldXZ : TEXCOORD1;
    // 静止水面からの波の高さ [m]（WaterSubsurface.hlsli）
    float waveHeight : TEXCOORD2;
    float3 normal : NORMAL0;
    float3 worldPosition : POSITION0;
    float3 tangent : TANGENT0;
    float3 bitangent : BINORMAL0;
    float4 clipPosCurrent : POSITION2;
    float4 clipPosPrev : POSITION3;
    // 画素の段（0 = 岸の格子、k = 輪 k、kWaterMeshLevelCoarse = 粗い格子。WaterShoreMesh.hlsli）
    nointerpolation float meshLevel : TEXCOORD3;
    // 沖から寄せる波の傾き（∂高さ/∂x, ∂高さ/∂z。WaterShoreRunup.hlsli の EvaluateShoreWave）
    float2 shoreWaveSlope : TEXCOORD4;
    // 砕けた波の泡（x = 被覆率 [0,1]・y = 段と浜を上がる水の泡を描く度合い [0,1]。FFTWater.VS の SampleShoreMeshVertexDisplacement）
    float2 shoreBreakFoam : TEXCOORD5;
};

// フレーム定数（b5。頂点シェーダーと共有）
#include "../Common/WaterFrameConstants.hlsli"
#include "../Common/WaterShoreMesh.hlsli"

/// @brief NDC 深度値をビュー空間線形深度（メートル単位）に変換する
/// @param ndcDepth  深度テクスチャから読んだ NDC 深度 [0,1]
/// @param nearZ     ニアクリップ距離
/// @param farZ      ファークリップ距離
float LinearizeDepth(float ndcDepth, float nearZ, float farZ)
{
    // D3D12 のデプスは [0, 1]（0 = near, 1 = far）
    // NDC → ビュー空間深度に変換する
    return (nearZ * farZ) / (farZ - ndcDepth * (farZ - nearZ));
}

/// @brief 画面の画素に写っているシーンのビュー空間線形深度 [m]（背景はファークリップ距離）
float LoadSceneViewDepth(uint2 pixelCoord)
{
    const float nearZ = max(gCameraNearZ, 1.0e-4f);
    const float farZ = max(gCameraFarZ, nearZ + 1.0e-3f);
    return LinearizeDepth(gSceneDepth.Load(int3(pixelCoord, 0)), nearZ, farZ);
}

/// @brief 引き伸ばしで混ぜる画素の深度の相対差に掛ける鋭さ（相対差 1/鋭さ で重みが 1/e）
static const float kRTUpsampleDepthSharpness = 20.0f;

/// @brief 引き伸ばしで、合わない画素に残す重みの下限（合う画素が無いときは双線形の重みだけで混ぜる）
static const float kRTUpsampleMinGeometryWeight = 1.0e-3f;

/// @brief 引き伸ばしで、光路長がそろっているとみなす差（光路長の最大に対する比）
static const float kRTUpsamplePathTolerance = 0.1f;

/// @brief 引き伸ばしで、光路長がそろっているとみなす差の下限 [m]
static const float kRTUpsamplePathToleranceMeters = 0.05f;

/// @brief 画面より粗い RT 屈折の結果を画面の画素へ引き伸ばす
/// @details 光路長がある画素を双線形の重みで混ぜる。光路長が食い違う画素があるときは、
///          シーンの深度が近い画素ほど重く混ぜる。
///          アルファは光路長と色の成否を詰めた値なので混ぜずに作り直す。
///          混ぜる画素が無いときは、いちばん重みの大きい画素の値（理由コード）をそのまま返す。
float4 UpsampleRTWaterRefraction(uint2 pixelCoord, uint traceScale, uint2 traceSize, uint2 fullSize)
{
    const WaterRTUpsampleTaps taps = BuildWaterRTUpsampleTaps(pixelCoord, traceScale, traceSize);

    float4 tapValue[4];
    float tapPath[4];
    bool tapValid[4];
    float minPath = 1.0e30f;
    float maxPath = 0.0f;
    float4 nearest = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float nearestWeight = -1.0f;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        tapValue[i] = gRTWaterRefractionColor.Load(int3(taps.coord[i], 0));
        if (taps.weight[i] > nearestWeight)
        {
            nearestWeight = taps.weight[i];
            nearest = tapValue[i];
        }
        tapValid[i] = IsRTPathValid(tapValue[i].a) > 0.5f;
        tapPath[i] = tapValid[i] ? DecodeRTOpticalPath(tapValue[i].a) : 0.0f;
        if (tapValid[i])
        {
            minPath = min(minPath, tapPath[i]);
            maxPath = max(maxPath, tapPath[i]);
        }
    }

    float geometryWeight[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    [branch]
    if (maxPath - minPath > maxPath * kRTUpsamplePathTolerance + kRTUpsamplePathToleranceMeters)
    {
        const float centerDepth = LoadSceneViewDepth(pixelCoord);
        [unroll]
        for (int j = 0; j < 4; ++j)
        {
            const float sourceDepth = LoadSceneViewDepth(WaterRTTraceToFullPixel(uint2(taps.coord[j]), traceScale, fullSize));
            const float relativeDepthDiff = abs(sourceDepth - centerDepth) / max(centerDepth, 1.0e-3f);
            geometryWeight[j] = max(exp(-relativeDepthDiff * kRTUpsampleDepthSharpness), kRTUpsampleMinGeometryWeight);
        }
    }

    float3 colorSum = float3(0.0f, 0.0f, 0.0f);
    float pathSum = 0.0f;
    float colorValidSum = 0.0f;
    float weightSum = 0.0f;
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        const float weight = tapValid[k] ? taps.weight[k] * geometryWeight[k] : 0.0f;
        colorSum += tapValue[k].rgb * weight;
        pathSum += tapPath[k] * weight;
        colorValidSum += IsRTColorValid(tapValue[k].a) * weight;
        weightSum += weight;
    }

    if (weightSum <= 0.0f)
    {
        return nearest;
    }
    return float4(colorSum / weightSum, EncodeHitAlpha(pathSum / weightSum, colorValidSum >= 0.5f * weightSum));
}

/// @brief 画素の RT 屈折の結果（RT 屈折を読まない水面は、どの画素もヒットなしのアルファ 0）
float4 SampleRTWaterRefraction(uint2 pixelCoord)
{
    if (gRTRefractionEnabled == 0)
    {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    uint traceWidth = 1;
    uint traceHeight = 1;
    gRTWaterRefractionColor.GetDimensions(traceWidth, traceHeight);
    uint fullWidth = 1;
    uint fullHeight = 1;
    gSceneDepth.GetDimensions(fullWidth, fullHeight);
    const uint traceScale = GetWaterRTTraceScale(fullWidth, traceWidth);
    if (traceScale == 1)
    {
        return gRTWaterRefractionColor.Load(int3(pixelCoord, 0));
    }
    return UpsampleRTWaterRefraction(
        pixelCoord, traceScale, uint2(traceWidth, traceHeight), uint2(fullWidth, fullHeight));
}

/// @brief 画素の水面の日向率（0 = 水より上の遮蔽物の影 / 1 = 日向）
/// @details 画面より粗い結果は、同じパスの反射が水面の点を求められた画素だけを双線形の重みで混ぜる
float SampleWaterSunVisibility(uint2 pixelCoord)
{
    uint traceWidth = 1;
    uint traceHeight = 1;
    gWaterSunVisibility.GetDimensions(traceWidth, traceHeight);
    uint fullWidth = 1;
    uint fullHeight = 1;
    gSceneDepth.GetDimensions(fullWidth, fullHeight);
    const uint traceScale = GetWaterRTTraceScale(fullWidth, traceWidth);
    if (traceScale == 1)
    {
        return gWaterSunVisibility.Load(int3(pixelCoord, 0));
    }

    const WaterRTUpsampleTaps taps =
        BuildWaterRTUpsampleTaps(pixelCoord, traceScale, uint2(traceWidth, traceHeight));
    float visibilitySum = 0.0f;
    float weightSum = 0.0f;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const bool onWater = gReflectionTexture.Load(int3(taps.coord[i], 0)).a >= kRTSuccessRangeMin;
        const float weight = taps.weight[i] * (onWater ? 1.0f : kRTUpsampleMinGeometryWeight);
        visibilitySum += gWaterSunVisibility.Load(int3(taps.coord[i], 0)) * weight;
        weightSum += weight;
    }
    return (weightSum > 0.0f) ? visibilitySum / weightSum : gWaterSunVisibility.Load(int3(taps.coord[0], 0));
}

#endif // WATER_SURFACE_RESOURCES_INCLUDED
