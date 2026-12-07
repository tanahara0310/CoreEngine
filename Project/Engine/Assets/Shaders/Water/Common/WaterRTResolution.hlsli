// ============================================================
// 水面のレイトレ（屈折・反射・コースティクス）を画面より粗い解像度で撃つときの画素の対応
// 撃つ側は結果の 1 画素が受け持つ画面の画素を、読む側は画面の画素を囲む結果の 4 画素と双線形の重みを求める。
// 解像度の比は結果の画像と画面の画素数から決める（1 = 画面と同じ・2 = 半分）。
// ============================================================
#ifndef WATER_RT_RESOLUTION_INCLUDED
#define WATER_RT_RESOLUTION_INCLUDED

/// @brief 結果の 1 画素が受け持つ画面の画素の 1 辺の数（1 か 2）
/// @param fullWidth  画面の横の画素数
/// @param traceWidth 結果の画像の横の画素数
uint GetWaterRTTraceScale(uint fullWidth, uint traceWidth)
{
    return (traceWidth < fullWidth) ? 2u : 1u;
}

/// @brief 結果の画素の値を求める画面の画素（受け持つ 2×2 の右下。RTShadow・RTAO と同じ）
uint2 WaterRTTraceToFullPixel(uint2 traceCoord, uint traceScale, uint2 fullSize)
{
    return min(traceCoord * traceScale + (traceScale >> 1), fullSize - 1u);
}

/// @brief 画面の画素を囲む結果の 4 画素と、その双線形の重み
struct WaterRTUpsampleTaps
{
    int2 coord[4];
    float weight[4];
};

/// @brief 画面の画素を囲む結果の 4 画素と双線形の重みを求める
/// @param pixelCoord 画面の画素
/// @param traceScale GetWaterRTTraceScale の値
/// @param traceSize  結果の画像の画素数
WaterRTUpsampleTaps BuildWaterRTUpsampleTaps(uint2 pixelCoord, uint traceScale, uint2 traceSize)
{
    // 結果の画素 t は画面の画素 t × 比 + 比 / 2 の値なので、画面の画素を結果の画素の連続した座標へ直す
    const float2 continuous = (float2(pixelCoord) - float(traceScale >> 1)) / float(traceScale);
    const int2 base = int2(floor(continuous));
    const float2 fraction = continuous - float2(base);

    WaterRTUpsampleTaps taps;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const int2 offset = int2(i & 1, i >> 1);
        taps.coord[i] = clamp(base + offset, int2(0, 0), int2(traceSize) - 1);
        taps.weight[i] = ((offset.x != 0) ? fraction.x : 1.0f - fraction.x)
                       * ((offset.y != 0) ? fraction.y : 1.0f - fraction.y);
    }
    return taps;
}

/// @brief 画面の位置（画素の単位。画素の中心は +0.5）を、結果の画像を双線形で引く UV へ直す
float2 WaterRTFullToTraceUV(float2 fullPosition, uint traceScale, uint2 traceSize)
{
    const float2 continuous = (fullPosition - 0.5f - float(traceScale >> 1)) / float(traceScale);
    return (continuous + 0.5f) / float2(traceSize);
}

#endif // WATER_RT_RESOLUTION_INCLUDED
