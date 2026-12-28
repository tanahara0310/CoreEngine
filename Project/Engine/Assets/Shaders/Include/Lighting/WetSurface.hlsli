// ============================================================
// 水が引いたあとの濡れ跡（DeferredLighting.PS.hlsl と RT の当たった点の照明が使う関数群）
// ------------------------------------------------------------
// 濡れ具合は高さだけで決まる表（C++ 側 WaterWetnessHistory が作る）を、面の高さで引く。
//   - 表の下端は今の水面。下端から上へ等間隔に濡れ具合が並ぶ
//   - 水面より下の面は濡れている（深い所は水中の扱いに任せて弱める）
//   - 水面の範囲の外は濡らさない
//
// 【include する側の決まり】表の n 番目の濡れ具合を返す LoadWetSurfaceSample(uint n) を
// 定義すること（表の置き場所はシェーダーごとに違う）。
// ============================================================
#ifndef WET_SURFACE_INCLUDED
#define WET_SURFACE_INCLUDED

/// @brief 表の n 番目の濡れ具合（include する側が定義する）
float LoadWetSurfaceSample(uint n);

/// @brief 表の標本数（C++ 側 kWaterWetnessSampleCount と同じ）
static const uint kWetSurfaceSampleCount = 64u;
/// @brief 表を詰める float4 の数
static const uint kWetSurfaceTableVectorCount = kWetSurfaceSampleCount / 4u;
/// @brief 水面より下で濡れ跡を弱め切る深さ [m]
static const float kWetSurfaceBelowFadeDepth = 0.5f;
/// @brief 濡れきった面の粗さの上限（水の膜で表面がなめらかになる）
static const float kWetSurfaceRoughness = 0.25f;

/// @brief 画面の画素の濡れ具合を求める値
// C++ 側 DeferredLightingTechnique::WetSurfaceConstants と一致させること
struct WetSurfaceConstants
{
    uint enabled;              // 1 = 濡れ跡を描く
    float bottomHeight;        // 表の下端（今の水面の高さ）[m]
    float samplesPerMeter;     // 1 m あたりの標本の数
    uint swashEnabled;         // 1 = 浜を上がった膜の濡れ跡（gSwashWetness）を読む
    float2 regionCenterXZ;     // 水面の範囲
    float2 regionHalfExtentXZ;
    float2 swashOriginXZ;      // 浜を上がった膜の濡れ跡のテクセル (0, 0) のワールド XZ [m]
    float swashTexelsPerMeter; // 浜を上がった膜の濡れ跡の 1 m あたりのテクセル数
    float swashRestHeight;     // 今の静水面の高さ [m]
    float4 wetness[kWetSurfaceTableVectorCount]; // 下端から上へ並べた濡れ具合（4 つずつ詰める）
};

/// @brief 面の濡れ具合 [0,1]
/// @param bottomHeight    表の下端（今の水面の高さ）[m]
/// @param samplesPerMeter 1 m あたりの標本の数
float SampleWetSurface(
    float3 worldPos,
    float bottomHeight,
    float samplesPerMeter,
    float2 regionCenterXZ,
    float2 regionHalfExtentXZ)
{
    if (any(abs(worldPos.xz - regionCenterXZ) > regionHalfExtentXZ))
    {
        return 0.0f;
    }
    const float heightAboveWater = worldPos.y - bottomHeight;
    if (heightAboveWater < 0.0f)
    {
        return saturate(1.0f + heightAboveWater / kWetSurfaceBelowFadeDepth);
    }
    const float position = heightAboveWater * samplesPerMeter;
    const float lastSample = (float)(kWetSurfaceSampleCount - 1u);
    if (position >= lastSample)
    {
        return 0.0f;
    }
    const uint index = (uint)position;
    return lerp(LoadWetSurfaceSample(index), LoadWetSurfaceSample(index + 1u), position - (float)index);
}

/// @brief 濡れ具合で粗さを下げる
float ApplyWetRoughness(float roughness, float wetness)
{
    return lerp(roughness, min(roughness, kWetSurfaceRoughness), wetness);
}

/// @brief 濡れて水がしみ込んだ面の色（反射率）
/// @param wetness 濡れ [0,1]
/// @note 鏡面反射率は濡れても変わらないので、F0 を求めた後に掛ける
float3 ApplyWetDarkening(float3 albedo, float wetness)
{
    const float kWetAlbedoFactor = 0.62f;
    return albedo * lerp(1.0f, kWetAlbedoFactor, wetness);
}

#endif // WET_SURFACE_INCLUDED
