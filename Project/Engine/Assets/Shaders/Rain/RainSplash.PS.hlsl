// ============================================================
// 水はね：放物線を描いて飛ぶ、いくつかの水の粒
// ============================================================

#include "RainDrop.hlsli"
#include "../Include/Rain/RainRandom.hlsli"

static const uint kDropletCount = 5;
/// @brief 粒の半径（四角形の幅を 1 としたとき）
static const float2 kDropletRadius = float2(0.035f, 0.075f);

float4 main(RainDropVertex input) : SV_TARGET0
{
    const float age = input.variation.y;
    const float2 position = float2(input.uv.x - 0.5f, input.uv.y);
    float shape = 0.0f;
    for (uint i = 0; i < kDropletCount; ++i)
    {
        const float4 random = RainRandom(uint4(asuint(input.variation.x), i, 0u, 41u));
        // 左右へ広がりながら上がって落ちる
        const float2 droplet = float2((random.x - 0.5f) * 0.9f * age,
            lerp(1.2f, 3.4f, random.y) * age - 3.4f * age * age);
        const float radius = lerp(kDropletRadius.x, kDropletRadius.y, random.z);
        shape = max(shape, 1.0f - smoothstep(radius * 0.4f, radius, length(position - droplet)));
    }
    return float4(input.color.rgb, input.color.a * shape * (1.0f - age * age));
}
