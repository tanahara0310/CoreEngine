// LensFlareCommon.hlsli - レンズフレアの共通の定数と関数
// C++ 側 LensFlare::LensFlareConstants と同じ並び（128 バイト）。

#ifndef LENS_FLARE_COMMON_HLSLI
#define LENS_FLARE_COMMON_HLSLI
#include "ShaderMath.hlsli"  // PI・TWO_PI
#include "ColorSpace.hlsli"  // Luminance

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
    uint2 gSourceSize;          // にじみの源とゴーストの解像度（フルの 1/2）

    float gGlareIntensity;      // にじみの強さ（散らす光の割合）
    float gGlareNorm;           // にじみの段の重みの和の逆数
    float gHistoryReset;        // 1 = 太陽の明るさの平均を捨てて測り直す
    float gIntensity;           // 全体の強さ

    float gGhostScale;          // ゴーストの倍率に掛ける値
    float gApertureBlades;      // 絞り羽根の枚数
    float gApertureRotation;    // 絞りの回転 [rad]
    float gApertureRoundness;   // 羽根の丸み（0 = 直線、1 = 円）

    float2 gSensorSize;         // 画面に当てるセンサーの大きさ [mm]
    float gStarburstScale;      // 光芒の明るさ（波長 [mm] を掛けて使う）
    float gStarburstCore;       // 光芒を太陽の近くで弱める半径 [mm]

    float gStarburstWidth;      // 光芒の付け根の太さ [mm]
    float gStarburstFan;        // 羽根の丸みで光芒が扇に広がる割合（距離に掛ける）
    uint gGhostCount;           // ゴーストの数
    float gPad0;

    float4 gTint;               // 全体の色（rgb）
};

// UV の差を、画面の高さを 1 とした縦横等しい長さへ直す
float2 LensFlareToAspect(float2 uvDelta)
{
    return float2(uvDelta.x * gAspect, uvDelta.y);
}

// スクリーン UV をセンサーの位置 [mm]（中心が原点・x は右・y は上）へ直す
float2 LensFlareUvToSensor(float2 uv)
{
    return float2((uv.x - 0.5f) * gSensorSize.x, (0.5f - uv.y) * gSensorSize.y);
}

// 閾値を超えた分の割合（ソフトニー付き）
float LensFlareThresholdWeight(float lum)
{
    const float k = gThreshold * gSoftKnee;
    float soft = clamp(lum - gThreshold + k, 0.0f, 2.0f * k);
    soft = soft * soft / (4.0f * k + 1e-5f);
    return max(soft, lum - gThreshold) / max(lum, 1e-5f);
}

// 絞りの形の値（外接円の半径を 1 とした位置 u で、縁が 1）と u についての勾配。
// 羽根の縁は弦から丸み分だけ外へ膨らむ。近い辺の向きは隣の辺と滑らかに混ぜる。
float LensFlareApertureLevel(float2 u, out float2 gradient)
{
    const float len = length(u);
    if (len < 1e-6f)
    {
        gradient = 0.0f;
        return 0.0f;
    }
    const float blades = max(gApertureBlades, 3.0f);
    const float seg = TWO_PI / blades;
    const float phi = atan2(u.y, u.x) - gApertureRotation;
    const float k = floor(phi / seg);
    const float a = phi - (k + 0.5f) * seg;

    // 今の辺と前後の辺の法線との向きの近さを重みにする
    static const float kSharpness = 40.0f;
    float sinA, cosA, sinSeg, cosSeg;
    sincos(a, sinA, cosA);
    sincos(seg, sinSeg, cosSeg);
    const float d0 = cosA;
    const float dNext = cosA * cosSeg + sinA * sinSeg;
    const float dPrev = cosA * cosSeg - sinA * sinSeg;
    const float wNext = exp(kSharpness * (dNext - d0));
    const float wPrev = exp(kSharpness * (dPrev - d0));
    const float invSum = 1.0f / (1.0f + wNext + wPrev);

    // 今の辺の法線は、u の向きを a だけ戻した向き
    const float2 dir = u / len;
    const float2 n0 = float2(dir.x * cosA + dir.y * sinA, -dir.x * sinA + dir.y * cosA);
    const float2 nNext = float2(n0.x * cosSeg - n0.y * sinSeg, n0.x * sinSeg + n0.y * cosSeg);
    const float2 nPrev = float2(n0.x * cosSeg + n0.y * sinSeg, -n0.x * sinSeg + n0.y * cosSeg);
    const float2 normal = (n0 + wNext * nNext + wPrev * nPrev) * invSum;
    const float m = len * (d0 + wNext * dNext + wPrev * dPrev) * invSum;

    // 縁までの距離 r(φ) = (1 - ρ) cos(π/n) / cos(a) + ρ を、|u| m / ((1 - ρ) cos(π/n) |u| + ρ m) の形で比べる
    const float rho = gApertureRoundness;
    const float cosHalf = cos(PI / blades);
    const float denominator = (1.0f - rho) * cosHalf * len + rho * m;
    const float level = len * m / denominator;
    gradient = ((m * dir + len * normal) * denominator
              - len * m * ((1.0f - rho) * cosHalf * dir + rho * normal)) / (denominator * denominator);
    return level;
}

#endif // LENS_FLARE_COMMON_HLSLI
