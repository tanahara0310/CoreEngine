// ============================================================
// 雨粒：両端と縁を薄くした筋
// ============================================================

#include "RainDrop.hlsli"

float4 main(RainDropVertex input) : SV_TARGET0
{
    const float2 fromCenter = abs(input.uv * 2.0f - 1.0f);
    const float shape = (1.0f - fromCenter.x * fromCenter.x) * saturate((1.0f - fromCenter.y) * 3.0f);
    return float4(input.color.rgb, input.color.a * shape);
}
