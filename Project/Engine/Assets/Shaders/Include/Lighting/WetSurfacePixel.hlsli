#ifndef WET_SURFACE_PIXEL_INCLUDED
#define WET_SURFACE_PIXEL_INCLUDED

// ============================================================
// 画面の画素に写っている面の濡れ具合（DeferredLighting.PS.hlsl と、物の映り込みが使う）
// ------------------------------------------------------------
// 【include する側の決まり】WetSurface.hlsli を取り込み、次の 3 つを宣言してから include すること。
//   ConstantBuffer<WetSurfaceConstants> gWetSurface
//   Texture2D<float4> gSwashWetness … 浜を上がった膜の濡れ跡（岸の格子の頂点ごとの値。WaterShoreMeshDisplacement.CS）。
//                                     x = 砂の暗さ・y = 砂のつや [0,1]、z = 今の静水面からの砂の高さ [m]
//   SamplerState gSampler           … 線形補間・端で止める
// ============================================================

/// @brief 砂の高さからこの高さまで上の面は、浜を上がった膜の濡れ跡をそのまま付け、その倍の高さで 0 にする [m]
static const float kSwashWetSurfaceMargin = 0.25f;

float LoadWetSurfaceSample(uint n)
{
    return gWetSurface.wetness[n >> 2][n & 3u];
}

/// @brief 浜を上がった膜の濡れ跡（x = 暗さ・y = つや [0,1]）
/// @details 岸の格子の頂点の値を位置で補間する。砂の高さより上の面ほど弱める。水面の範囲と格子の外は 0
float2 SampleSwashWetness(float3 worldPos)
{
    if (any(abs(worldPos.xz - gWetSurface.regionCenterXZ) > gWetSurface.regionHalfExtentXZ))
    {
        return float2(0.0f, 0.0f);
    }
    uint width;
    uint height;
    gSwashWetness.GetDimensions(width, height);
    const float2 texel = (worldPos.xz - gWetSurface.swashOriginXZ) * gWetSurface.swashTexelsPerMeter;
    if (any(texel < 0.0f) || any(texel > float2(width - 1u, height - 1u)))
    {
        return float2(0.0f, 0.0f);
    }
    const float4 wet = gSwashWetness.SampleLevel(gSampler, (texel + 0.5f) / float2(width, height), 0.0f);
    const float aboveSand = worldPos.y - (gWetSurface.swashRestHeight + wet.z);
    return saturate(wet.xy) * (1.0f - smoothstep(kSwashWetSurfaceMargin, 2.0f * kSwashWetSurfaceMargin, aboveSand));
}

/// @brief 面の濡れ具合（x = 暗さ・y = つや [0,1]）
/// @details 潮の濡れ跡は暗さとつやに同じ値、浜を上がった膜の濡れ跡は別の値を使い、大きい方を取る
float2 SamplePixelWetness(float3 worldPos)
{
    if (gWetSurface.enabled == 0)
    {
        return float2(0.0f, 0.0f);
    }
    const float tide = SampleWetSurface(
        worldPos, gWetSurface.bottomHeight, gWetSurface.samplesPerMeter,
        gWetSurface.regionCenterXZ, gWetSurface.regionHalfExtentXZ);
    float2 wetness = float2(tide, tide);
    if (gWetSurface.swashEnabled != 0)
    {
        wetness = max(wetness, SampleSwashWetness(worldPos));
    }
    return wetness;
}

#endif // WET_SURFACE_PIXEL_INCLUDED
