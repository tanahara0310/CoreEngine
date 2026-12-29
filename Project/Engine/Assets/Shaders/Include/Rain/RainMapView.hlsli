#ifndef RAIN_MAP_VIEW_HLSLI
#define RAIN_MAP_VIEW_HLSLI

/// @brief 雨の地図の置き方
// CPU 側 Graphics/Rain/RainGpuTypes.h の MapView と一致させること
struct RainMapView
{
    float2 slope;     // 1 m 上がるごとに、雨の筋が横へずれる量
    float2 center;    // 地図の真ん中の XZ（高さ 0 の所）[m]
    float halfExtent; // 地図の半分の広さ [m]
    uint enabled;     // 1 = 地図がある
    float2 pad;
};

#endif // RAIN_MAP_VIEW_HLSLI
