#ifndef LIGHT_PROFILE_HLSLI
#define LIGHT_PROFILE_HLSLI

// ============================================================
// 配光の表（IES）：灯具が、向きごとにどれだけ強く光るか（いちばん強い向きを 1 とする）
// 1 灯具 = 水平角 kLightProfileHorizontalSteps 列 × 垂直角 kLightProfileVerticalSteps 段の、16 ビットの小数
// （並びは C++ 側 LightProfile と一致させる）
// ============================================================

#include "../Common/ShaderMath.hlsli"

static const uint kLightProfileVerticalSteps = 128u;  // 0～180 度（両端を含む）
static const uint kLightProfileHorizontalSteps = 32u; // 0～360 度（360 度は 0 度と同じ列）
static const uint kLightProfileWords = kLightProfileVerticalSteps * kLightProfileHorizontalSteps / 2u;

float LoadLightProfile(StructuredBuffer<uint> profiles, uint profile, uint column, uint row)
{
    const uint index = column * kLightProfileVerticalSteps + row;
    return f16tof32(profiles[profile * kLightProfileWords + (index >> 1u)] >> ((index & 1u) * 16u));
}

/// @brief 灯具から見た向きの強さを引く
/// @param fromLight ライトから点への向き（正規化済み）
/// @param down      垂直角 0 度の向き
/// @param front     水平角 0 度の向き
float SampleLightProfile(StructuredBuffer<uint> profiles, uint profile, float3 fromLight, float3 down, float3 front)
{
    const float vertical = acos(clamp(dot(fromLight, down), -1.0f, 1.0f)) / PI * float(kLightProfileVerticalSteps - 1u);
    const float2 side = float2(dot(fromLight, front), dot(fromLight, cross(down, front)));
    const float turn = dot(side, side) > 1.0e-10f ? atan2(side.y, side.x) / TWO_PI : 0.0f;
    const float horizontal = frac(turn) * float(kLightProfileHorizontalSteps);

    const uint row = min(uint(vertical), kLightProfileVerticalSteps - 2u);
    const uint column = uint(horizontal) % kLightProfileHorizontalSteps;
    const uint nextColumn = (column + 1u) % kLightProfileHorizontalSteps;
    const float rowBlend = saturate(vertical - float(row));
    const float near = lerp(LoadLightProfile(profiles, profile, column, row),
        LoadLightProfile(profiles, profile, column, row + 1u), rowBlend);
    const float far = lerp(LoadLightProfile(profiles, profile, nextColumn, row),
        LoadLightProfile(profiles, profile, nextColumn, row + 1u), rowBlend);
    return lerp(near, far, frac(horizontal));
}

#endif // LIGHT_PROFILE_HLSLI
