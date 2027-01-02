// ============================================================
// 水面法線の解決（Water.PS.hlsl 専用）
// ------------------------------------------------------------
// ピクセル単位の面法線（FFT の全カスケードの合成。法線の画像のミップと異方性フィルタで縮小する）。
// ============================================================
#ifndef WATER_NORMALS_INCLUDED
#define WATER_NORMALS_INCLUDED

#include "WaterSurfaceResources.hlsli"
#include "../Common/WaterRippleGrid.hlsli"

/// @brief 波紋の傾きを法線へ足し、画素より細かくて外した分を平均二乗傾斜へ足す
/// @details 波紋は描かれた水面に乗る波なので、変位した後の worldPosition.xz で読む
float3 ApplyRippleToNormal(WaterPSInput input, float3 normal, inout float unresolvedMeanSquareSlope)
{
    const float2 worldXZ = input.worldPosition.xz;
    const float footprintMeters = max(length(ddx(worldXZ)), length(ddy(worldXZ))) * gPixelFootprintScale;
    if (gRippleEnabled == 0)
    {
        return normal;
    }
    float rippleUnresolved;
    const float2 rippleSlope = EvaluateRippleSlope(
        gWaterRipple, worldXZ, footprintMeters,
        gRippleOriginsXZ01, gRippleOrigin2XZ, gRippleInvSizes, gRippleStrength, rippleUnresolved);
    unresolvedMeanSquareSlope += rippleUnresolved;
    return AddRippleSlopeToNormal(normal, rippleSlope);
}

/// @brief カスケードごとの法線の画像を読んで合算し、画素ごとの面法線を作る
/// @details FFT Ocean は法線の画像を画素ごとに読み直し、頂点の密度に依らない法線にする。
///          各カスケードの傾き（nLocal.xz / nLocal.y）をワールドへ戻して足してから法線へ直す。
///          法線の画像はミップを持ち、WRAP の異方性フィルタ（gSampler）で読む。画素より細かい波は
///          ミップで平均され、平均で消えた傾きの分散（.w）を unresolvedMeanSquareSlope へ足す。
/// @param unresolvedMeanSquareSlope 法線から外れた傾きの分散（呼び出し側でラフネスへ足す）
float3 ResolveSurfaceNormal(WaterPSInput input, out float unresolvedMeanSquareSlope)
{
    unresolvedMeanSquareSlope = 0.0f;
    float3 vertexNormal = normalize(input.normal);
    if (gUseFFTOceanNormalMap == 0)
    {
        return ApplyRippleToNormal(input, vertexNormal, unresolvedMeanSquareSlope);
    }

    float3 tangent = normalize(input.tangent);
    float3 bitangent = normalize(input.bitangent);

    float2 slope = float2(0.0f, 0.0f);
    [unroll]
    for (int ci = 0; ci < kFFTCascadeCount; ++ci)
    {
        // 参照格子座標を回転格子系へ（FFTWater.VS の変位サンプリングと同一の引数）
        const float2 cuv = ComputeFFTCascadeUV(input.baseWorldXZ, ci);
        const float4 texel = gFFTOceanNormal.SampleBias(gSampler, float3(cuv, (float)ci), log2(gPixelFootprintScale));
        const float3 nLocal = normalize(texel.xyz * 2.0f - 1.0f); // (x=+texU, y=up, z=+texV)

        // テクスチャ格子系の傾きをワールドへ逆回転してから合算する
        const float2 slopeTex = nLocal.xz / max(nLocal.y, 1.0e-3f);
        slope += RotateFromFFTCascadeGrid(slopeTex, ci);

        // ミップの平均で消えた傾きの分散
        unresolvedMeanSquareSlope += max(texel.w, 0.0f);
    }

    // 波群エンベロープ: 変位（FFTWater.VS）と同じ変調を傾きへ掛け、幾何と法線を一致させる
    // （VS は baseWorldPos.xz で評価しているので引数も揃える）
    const float waveGroupEnvelope = ComputeFFTWaveGroupEnvelope(input.baseWorldXZ, gWaveGroupPhase);
    slope *= waveGroupEnvelope;
    unresolvedMeanSquareSlope *= waveGroupEnvelope * waveGroupEnvelope;
    // 沖から寄せる波（頂点で求めて補間した ∂高さ/∂x, ∂高さ/∂z。法線の xz ÷ y は −∂高さ/∂x なので引く）
    slope -= input.shoreWaveSlope;

    float3 combinedLocal = normalize(float3(slope.x, 1.0f, slope.y));
    const float3 waveNormal =
        normalize(combinedLocal.x * tangent + combinedLocal.y * vertexNormal + combinedLocal.z * bitangent);
    return ApplyRippleToNormal(input, waveNormal, unresolvedMeanSquareSlope);
}

#endif // WATER_NORMALS_INCLUDED
