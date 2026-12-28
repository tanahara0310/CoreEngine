#ifndef RAIN_EXPOSURE_HLSLI
#define RAIN_EXPOSURE_HLSLI

// ============================================================
// 雨の地図を引いて、雨が当たるかを求める関数
// ------------------------------------------------------------
// 【include する側の決まり】次の 3 つを宣言してから include すること。
//   ConstantBuffer<RainMapView> gRainMapView … 地図の置き方（この構造体は RainMapView.hlsli）
//   Texture2D<float> gRainMap                … 雨の地図
//   SamplerState gRainMapSampler             … 繰り返しのサンプラー
// ============================================================

#include "RainMapCommon.hlsli"

/// @brief 壁の画素が地図を引く所を、面の向きへずらす幅 [m]
static const float kRainWallOffset = 0.3f;
/// @brief 地図の端で「雨が当たる」へ移す幅 [m]
static const float kRainMapEdgeFade = 8.0f;
/// @brief 自分より上に物があると見なし始める高さの差 [m]（平らな面と、45 度の面）
static const float2 kRainHeightBias = float2(0.08f, 0.35f);

/// @brief 雨の筋が高さ 0 を通る所の XZ [m]
float2 RainColumn(float3 worldPos)
{
    return worldPos.xz - gRainMapView.slope * worldPos.y;
}

/// @brief 4x4 テクセルのうち、上に物が無い所の割合（3x3 の箱を、テクセルの間でなめらかに動かす）
/// @param bias 上にある物がこの高さの差に入ると、当たる割合が減り始める [m]。2 倍の差で 0 になる
float SampleOpenSky(float2 column, float height, float bias)
{
    const float2 position = column * kRainMapTexelsPerMeter - 0.5f;
    const float2 base = floor(position);
    const float2 f = position - base;
    const float4 weightX = float4(1.0f - f.x, 1.0f, 1.0f, f.x) / 3.0f;
    const float4 weightY = float4(1.0f - f.y, 1.0f, 1.0f, f.y) / 3.0f;
    float open = 0.0f;
    [unroll]
    for (int y = 0; y < 2; ++y)
    {
        [unroll]
        for (int x = 0; x < 2; ++x)
        {
            // 4 テクセルの角を引く（返る並びは (0,1)・(1,1)・(1,0)・(0,0)）
            const float2 corner = base + float2(x, y) * 2.0f;
            const float4 heights = gRainMap.GatherRed(gRainMapSampler, frac(corner / (float)kRainMapResolution));
            const float4 isOpen = saturate(2.0f - (heights - height) / bias);
            const float2 wx = float2(weightX[x * 2], weightX[x * 2 + 1]);
            const float2 wy = float2(weightY[y * 2], weightY[y * 2 + 1]);
            open += dot(isOpen, float4(wx.x * wy.y, wx.y * wy.y, wx.y * wy.x, wx.x * wy.x));
        }
    }
    return open;
}

/// @brief 地図の中か [0,1]（端へ向かって 0 になる。地図が無ければ 0）
float RainMapInside(float2 column)
{
    const float2 toEdge = gRainMapView.halfExtent - abs(column - gRainMapView.center);
    return gRainMapView.enabled != 0 ? saturate(min(toEdge.x, toEdge.y) / kRainMapEdgeFade) : 0.0f;
}

/// @brief 雨が当たる割合 [0,1]
/// @param faceNormal 面の向き（向きによらず調べるときは真上）
float SampleRainExposure(float3 worldPos, float3 faceNormal)
{
    const float3 position = worldPos + float3(faceNormal.x, 0.0f, faceNormal.z) * kRainWallOffset;
    const float2 column = RainColumn(position);
    const float inside = RainMapInside(column);
    if (inside <= 0.0f)
    {
        return 1.0f;
    }
    const float tilt = length(faceNormal.xz) / max(faceNormal.y, 0.5f);
    const float bias = lerp(kRainHeightBias.x, kRainHeightBias.y, saturate(tilt));
    return lerp(1.0f, SampleOpenSky(column, position.y, bias), inside);
}

#endif // RAIN_EXPOSURE_HLSLI
