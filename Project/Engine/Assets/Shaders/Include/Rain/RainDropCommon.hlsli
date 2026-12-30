#ifndef RAIN_DROP_COMMON_HLSLI
#define RAIN_DROP_COMMON_HLSLI

// ============================================================
// 雨粒と水はねを描くシェーダの共通部分
// 1 つずつの記録は持たず、番号と時刻から位置を計算する。
// ============================================================

#include "../Lighting/LightShadowVolume.hlsli"
#include "../PBR/PBR.hlsli"
#include "RainMapCommon.hlsli"
#include "RainMapView.hlsli"
#include "RainRandom.hlsli"

static const uint kRainLocalLightCount = 8;

/// @brief 雨を照らす、近くのライト（点光源とスポット）
struct RainLight
{
    float3 position;
    float range;     // 光の届く距離 [m]
    float3 color;    // 色と強さ
    float cosOuter;  // スポットの外の角度（点光源は -1）
    float3 direction;
    float cosInner;  // スポットの内の角度（点光源は -1 より小さい値）
};

// CPU 側 Graphics/Rain/RainGpuTypes.h の DropConstants と一致させること
cbuffer RainDropConstants : register(b0)
{
    float4x4 gViewProjection;
    float3 gCameraPosition;
    float gTime;             // 時刻 [秒]
    float3 gCameraForward;
    float gPixelAngle;       // 1 画素が見込む角度（1m 先での大きさ [m]）
    float3 gCameraRight;
    float gSkyLightScale;    // 空の光の倍率（0 = 空の光が無い）
    float3 gCameraUp;
    uint gLightCount;        // ライトの数
    float3 gRainDirection;   // 雨の落ちる向き（長さ 1）
    uint gWaterEnabled;      // 1 = 水面がある
    float4 gWaterRegion;     // 水面の範囲（xy = 中心の XZ・zw = 半分の広さ）[m]
    float gWaterHeight;      // 静かなときの水面の高さ [m]
    float3 gAmbientLight;    // 平行光源がまわりから回り込んで、雨粒を照らす光
    RainLight gLights[kRainLocalLightCount];
};

ConstantBuffer<RainMapView> gRainMapView : register(b1);
Texture2D<float> gRainMap : register(t0);
StructuredBuffer<float4> gSkyIrradianceSH : register(t1);
ConstantBuffer<LightCounts> gLightCounts : register(b2);
Texture3D<float4> gLightShadowVolume : register(t2); // 点光源・スポット・エリアの影の格子
SamplerState gLightShadowVolumeSampler : register(s0);

/// @brief 空の光のうち、目へ届く割合
static const float kSkyScatter = 0.45f;
/// @brief ライトの光のうち、目へ届く割合（横や後ろへ・光が進む先へ）
static const float2 kLightScatter = float2(0.06f, 0.5f);
/// @brief ライトの影を読むときの、光を受ける向きの偏り（視線の先から来る光ほど重く見る）
static const float kLightShadowAxis = 0.8f;

/// @brief 描かない頂点の位置（画面の外）
static const float4 kCulledPosition = float4(2.0f, 2.0f, 2.0f, 1.0f);

/// @brief 四角形の角（0〜1）。6 頂点で 2 枚の三角形
float2 QuadCorner(uint vertexId)
{
    static const float2 kCorners[6] = {
        float2(0, 0), float2(0, 1), float2(1, 0), float2(1, 0), float2(0, 1), float2(1, 1) };
    return kCorners[vertexId];
}

/// @brief 雨の筋の上でいちばん高い面の高さ [m]（地図が無いか、面が無ければ、とても低い値）
/// @param column 筋が高さ 0 を通る所の XZ
float LoadRainSurfaceHeight(float2 column)
{
    if (gRainMapView.enabled == 0 || any(abs(column - gRainMapView.center) >= gRainMapView.halfExtent))
    {
        return kRainMapNoSurface;
    }
    const int2 texel = (int2)floor(column * kRainMapTexelsPerMeter) & (int)(kRainMapResolution - 1);
    return gRainMap.Load(int3(texel, 0));
}

/// @brief center を真ん中にした幅 size の区間へ、size の倍数だけずらした値
float2 WrapAround(float2 value, float2 center, float size)
{
    return value + size * floor((center - value) / size + 0.5f);
}

/// @brief 雨粒に当たって目へ届く光
float3 LightRain(float3 position)
{
    float3 light = gAmbientLight * kSkyScatter;
    if (gSkyLightScale > 0.0f)
    {
        light += EvaluateSkyIrradianceSH9(gSkyIrradianceSH, float3(0.0f, 1.0f, 0.0f)) * (gSkyLightScale * kSkyScatter);
    }
    const float3 toCamera = normalize(gCameraPosition - position);
    float3 localLight = float3(0.0f, 0.0f, 0.0f);
    for (uint i = 0; i < gLightCount; ++i)
    {
        const RainLight source = gLights[i];
        const float3 offset = position - source.position;
        const float dist = length(offset);
        if (dist >= source.range)
        {
            continue;
        }
        const float3 direction = offset / max(dist, 1.0e-3f);
        const float ratio = dist / source.range;
        const float window = saturate(1.0f - ratio * ratio * ratio * ratio);
        const float cone = saturate((dot(direction, source.direction) - source.cosOuter)
            / max(source.cosInner - source.cosOuter, 1.0e-3f));
        // 水の粒は、光が進む先へ強く散らす（ライトの方を見ると明るい）
        const float forward = saturate(dot(direction, toCamera));
        const float scatter = lerp(kLightScatter.x, kLightScatter.y, forward * forward * forward);
        localLight += source.color * (window * window * cone * scatter / max(dist * dist, 0.25f));
    }
    return light + localLight * ReadLightShadowRatio(
        gLightShadowVolume, gLightShadowVolumeSampler, gLightCounts, position, toCamera * -kLightShadowAxis);
}

#endif // RAIN_DROP_COMMON_HLSLI
