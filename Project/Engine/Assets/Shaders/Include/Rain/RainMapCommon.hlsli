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
static const uint kRainMapTileMargin = 20;         // 区画のまわりに余分に測るテクセル数
static const uint kRainMapWorkSize = kRainMapTileSize + 2 * kRainMapTileMargin;
static const float kRainMapNoSurface = -1.0e6f;    // 何も無い所の高さ
static const float kRainGroundBasinScale = 0.1f;   // くぼみの深さを画像へ書くときの、1 にあたる深さ [m]
/// @brief 平らと見なす傾きと、水がとどまらない傾き（2 度と 5 度の tan）
static const float2 kRainFlatSlope = float2(0.0349f, 0.0875f);
/// @brief 壁の画素が地図を引く所を、面の向きへずらす幅 [m]
static const float kRainWallOffset = 0.3f;
/// @brief 自分より上に物があると見なし始める高さの差 [m]（平らな面と、45 度の面）
static const float2 kRainHeightBias = float2(0.08f, 0.35f);

/// @brief 面の向きで決まる、自分より上に物があると見なし始める高さの差 [m]
float RainHeightBias(float3 faceNormal)
{
    const float tilt = length(faceNormal.xz) / max(faceNormal.y, 0.5f);
    return lerp(kRainHeightBias.x, kRainHeightBias.y, saturate(tilt));
}

#endif // RAIN_MAP_COMMON_HLSLI
