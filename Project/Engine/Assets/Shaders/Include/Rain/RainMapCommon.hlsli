#ifndef RAIN_MAP_COMMON_HLSLI
#define RAIN_MAP_COMMON_HLSLI

// ============================================================
// 雨の地図の大きさと、レイが当たらなかった所の値
// ------------------------------------------------------------
// 雨の筋に沿って見下ろした、いちばん上の面の高さ [m] を並べた画像。
// テクセルの位置は、筋が高さ 0 を通る所の XZ。画像は繰り返して使い、中身はワールドの格子に固定する。
// CPU 側 Graphics/Rain/RainMap.cpp と一致させること。
// ============================================================

static const uint kRainMapResolution = 1024;       // 1 辺のテクセル数（2 の累乗）
static const float kRainMapTexelsPerMeter = 8.0f;  // 1 m あたりのテクセル数
static const uint kRainMapTileSize = 64;           // 1 回に作り直す区画の 1 辺のテクセル数
static const uint kRainMapTileMargin = 8;          // 区画のまわりに余分に測るテクセル数
static const uint kRainMapWorkSize = kRainMapTileSize + 2 * kRainMapTileMargin;
static const float kRainMapNoSurface = -1.0e6f;    // 何も無い所の高さ

#endif // RAIN_MAP_COMMON_HLSLI
