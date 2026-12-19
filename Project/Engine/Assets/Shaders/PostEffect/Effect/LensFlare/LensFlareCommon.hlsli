// LensFlareCommon.hlsli - レンズフレアの共通の定数と関数
// C++ 側 LensFlare::LensFlareConstants と同じ並び（128 バイト）。

#ifndef LENS_FLARE_COMMON_HLSLI
#define LENS_FLARE_COMMON_HLSLI
#include "ShaderMath.hlsli"  // PI・TWO_PI
#include "ColorSpace.hlsli"  // Luminance
#include "Hash.hlsli"        // HashSine11

cbuffer LensFlareParams : register(b0)
{
    float2 gSunUv;              // 太陽のスクリーン UV（画面の外でも投影した値）
    float gSunRadius;           // 太陽の視半径（画面の高さを 1 とした長さ）
    float gSunValid;            // 1 = 太陽がカメラの前にある

    float gAspect;              // 画面の幅 / 高さ
    float gThreshold;           // 光を拾う明るさの閾値（HDR）
    float gSoftKnee;            // 閾値付近のなめらかさ [0,1]
    float gSourceRadius;        // 光を拾う範囲（太陽の半径の倍数）

    uint2 gScreenSize;          // フル解像度
    uint2 gSourceSize;          // にじみの源の解像度（フルの 1/2）

    float gGlareIntensity;      // にじみの強さ（散らす光の割合）
    float gGlareNorm;           // にじみの段の重みの和の逆数
    float gHistoryReset;        // 1 = 太陽の明るさの平均を捨てて測り直す
    float gIntensity;           // 全体の強さ

    float gGhostIntensity;      // ゴーストの強さ
    float gGhostSize;           // ゴーストの大きさの倍率
    float gGhostFringe;         // ゴーストの縁の色ずれ
    float gApertureBlades;      // 絞り羽根の枚数

    float gApertureRotation;    // 絞りの回転 [rad]
    float gStarburstIntensity;  // 光芒の強さ
    float gStarburstLength;     // 光芒の長さ（画面の高さを 1 とした長さ）
    float gStarburstWidth;      // 光芒の太さ（画面の高さを 1 とした長さ）

    float gHaloIntensity;       // 太陽を囲む輪の強さ
    float gHaloRadius;          // 輪の半径（画面の高さを 1 とした長さ）
    float gHaloWidth;           // 輪の幅（画面の高さを 1 とした長さ）
    float gPad0;

    float4 gTint;               // 全体の色（rgb）
};

// UV の差を、画面の高さを 1 とした縦横等しい長さへ直す
float2 LensFlareToAspect(float2 uvDelta)
{
    return float2(uvDelta.x * gAspect, uvDelta.y);
}

// 閾値を超えた分の割合（ソフトニー付き）
float LensFlareThresholdWeight(float lum)
{
    const float k = gThreshold * gSoftKnee;
    float soft = clamp(lum - gThreshold + k, 0.0f, 2.0f * k);
    soft = soft * soft / (4.0f * k + 1e-5f);
    return max(soft, lum - gThreshold) / max(lum, 1e-5f);
}

// 正 N 角形の中心からの距離の比（1 で辺）
float LensFlarePolygonRatio(float2 d, float sides, float rotation)
{
    const float seg = TWO_PI / max(sides, 3.0f);
    float a = atan2(d.y, d.x) - rotation;
    a = a - seg * floor(a / seg) - seg * 0.5f;
    return length(d) * cos(a) / cos(seg * 0.5f);
}

#endif // LENS_FLARE_COMMON_HLSLI
