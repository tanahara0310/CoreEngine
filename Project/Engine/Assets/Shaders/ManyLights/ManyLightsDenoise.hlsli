#ifndef MANY_LIGHTS_DENOISE_HLSLI
#define MANY_LIGHTS_DENOISE_HLSLI

// ============================================================
// 大量のライトの照明：ざらつきを消す 2 つの段（Temporal・Spatial）が共用する部品
// 【include する側の決まり】ManyLightsCommon.hlsli を先に取り込むこと
// ============================================================

#include "../Include/Common/ColorSpace.hlsli"
#include "../Include/Common/Octahedral.hlsli"

/// @brief 同じ面かを確かめる値（法線 8 ビット x 2・奥行き 16 ビット）。0 = 無し
uint PackHistoryGuide(float3 normal, float viewDepth)
{
    const uint2 encoded = uint2(round(saturate(OctahedralEncode(normal) * 0.5f + 0.5f) * 255.0f));
    return encoded.x | (encoded.y << 8u) | (max(f32tof16(viewDepth), 1u) << 16u);
}

void UnpackHistoryGuide(uint packed, out float3 normal, out float viewDepth)
{
    normal = OctahedralDecode(float2(packed & 0xffu, (packed >> 8u) & 0xffu) / 255.0f * 2.0f - 1.0f);
    viewDepth = f16tof32(packed >> 16u);
}

float3 DecodeSurfaceNormal(float4 normalRoughness)
{
    return normalize(normalRoughness.rgb * 2.0f - 1.0f);
}

#endif // MANY_LIGHTS_DENOISE_HLSLI
