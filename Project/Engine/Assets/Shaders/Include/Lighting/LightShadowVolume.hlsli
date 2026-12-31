#ifndef LIGHT_SHADOW_VOLUME_HLSLI
#define LIGHT_SHADOW_VOLUME_HLSLI

// ============================================================
// ライトの影の格子（画面にそろえた粗い 3D の画像）
// 霧・半透明の物・水面・粒が、点光源・スポット・エリアの影をここから読む。
// 升 1 つに「影のある光」と「影の無い光」を持つ。どちらも色ごとに 4 つの値で、
// x = 全部の向きから届く量、yzw = 届く向きの偏り（向き × 量の合計）。
// 読む側は、影の無い式で求めた明るさに、2 つの比（0 = 全部が影・1 = 影が無い）を掛ける。
// 画像には、影のある光の R・G・B、影の無い光の R・G・B の 6 段を、奥行きの向きに並べて入れる。
// 奥行きの升は、手前ほど薄く、奥ほど厚い。
// ============================================================

#include "LightStructures.hlsli"

/// @brief 画像に並べる段の数
static const uint kLightShadowVolumeLayers = 6u;
/// @brief 格子の奥の端で、影を消し始める所（奥行きの升の並びの中の割合）
static const float kLightShadowVolumeFadeStart = 0.9f;

/// @brief 奥行きの升の並びの中の位置（0 = 手前の端・枚数 = 奥の端）から、カメラからの奥行き [m] を求める
float LightShadowVolumeSliceToDepth(LightCounts counts, float slice)
{
    return (exp2(slice / (float(counts.shadowVolumeSize.z) * counts.shadowVolumeLogScale)) - 1.0f)
        / counts.shadowVolumeDepthScale;
}

/// @brief カメラからの奥行き [m] から、奥行きの升の並びの中の割合（0〜1。奥の端より遠い点は 1 を超える）を求める
float LightShadowVolumeDepthToRatio(LightCounts counts, float viewZ)
{
    return log2(1.0f + max(viewZ, 0.0f) * counts.shadowVolumeDepthScale) * counts.shadowVolumeLogScale;
}

/// @brief 画面の位置と奥行きから、画像を引く位置を求める（端の升の中心までに収める）
/// @param uv 画面の UV
/// @param depthRatio LightShadowVolumeDepthToRatio の値
/// @return xy = 画像の UV、z = 段の中の升の位置
float3 LightShadowVolumePosition(LightCounts counts, float2 uv, float depthRatio)
{
    const float3 size = float3(counts.shadowVolumeSize);
    const float3 cell = float3(uv * counts.shadowVolumeUvScale, depthRatio) * size;
    const float3 inside = clamp(cell, 0.5f, size - 0.5f);
    return float3(inside.xy / size.xy, inside.z);
}

/// @brief 影の格子の 1 段を引く
/// @param layer 0〜2 = 影のある光の R・G・B、3〜5 = 影の無い光の R・G・B
float4 SampleLightShadowLayer(Texture3D<float4> volume, SamplerState linearSampler, LightCounts counts,
    float3 position, uint layer)
{
    const float slices = float(counts.shadowVolumeSize.z);
    const float w = (position.z + float(layer) * slices) / (slices * float(kLightShadowVolumeLayers));
    return volume.SampleLevel(linearSampler, float3(position.xy, w), 0.0f);
}

/// @brief 点に届くライトの光のうち、影にならずに届く割合（色ごと）
/// @param axis 光を受ける向き。長さ 1 なら、その向きに法線がある面・0 なら、どの向きの光も同じに受ける物
float3 ReadLightShadowRatio(Texture3D<float4> volume, SamplerState linearSampler, LightCounts counts,
    float3 worldPosition, float3 axis)
{
    if (counts.shadowVolumeSize.z == 0u)
    {
        return 1.0f.xxx;
    }
    const float depthRatio = LightShadowVolumeDepthToRatio(counts, dot(float4(worldPosition, 1.0f), counts.gridViewZ));
    if (depthRatio >= 1.0f)
    {
        return 1.0f.xxx;
    }
    const float4 clip = mul(float4(worldPosition, 1.0f), counts.gridViewProj);
    const float2 ndc = clip.xy / max(clip.w, 1.0e-4f);
    const float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
    const float3 position = LightShadowVolumePosition(counts, uv, depthRatio);

    const float4 weights = float4(1.0f, axis);
    float3 shadowed;
    float3 unshadowed;
    [unroll]
    for (uint i = 0u; i < 3u; ++i)
    {
        shadowed[i] = dot(SampleLightShadowLayer(volume, linearSampler, counts, position, i), weights);
        unshadowed[i] = dot(SampleLightShadowLayer(volume, linearSampler, counts, position, i + 3u), weights);
    }
    // 光の届かない色は、影の無い式の値も 0 なので 1 のままにする
    const float3 hasLight = step(1.0e-4f, unshadowed);
    const float3 ratio = lerp(1.0f.xxx, saturate(shadowed / max(unshadowed, 1.0e-4f)), hasLight);
    return lerp(ratio, 1.0f.xxx, smoothstep(kLightShadowVolumeFadeStart, 1.0f, depthRatio));
}

#endif // LIGHT_SHADOW_VOLUME_HLSLI
