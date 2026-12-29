#ifndef RAIN_RIPPLE_COMMON_HLSLI
#define RAIN_RIPPLE_COMMON_HLSLI

/// @brief 波紋の画像の 1 辺のテクセル数（CPU 側 Graphics/Rain/RainRippleMap.cpp と同じ）
static const uint kRainRippleResolution = 256;
/// @brief 波紋の画像 1 枚が覆う広さ [m]（繰り返して敷き詰める）
static const float kRainRippleTileMeters = 1.5f;

#endif // RAIN_RIPPLE_COMMON_HLSLI
