// ============================================================
// 雨の地図 3：区画の高さと、地面の形（くぼみ・水のとどまりやすさ）を地図へ写す
// ============================================================

#include "../Include/Rain/RainMapUpdate.hlsli"

StructuredBuffer<float> gSource : register(t0);
RWTexture2D<float> gRainMapOutput : register(u0);
RWTexture2D<float2> gRainGroundOutput : register(u1); // x = くぼみの深さ（0.5 が 0）・y = 水のとどまりやすさ

/// @brief まわりの高さを集める半径 [テクセル]（内・外）
/// @details 外の半径と RainMapFilter.CS.hlsl の 2 回分の半径の合計が、kRainMapTileMargin に収まること
static const float2 kBasinRadius = float2(4.0f, 10.0f);
/// @brief これより高い隣は壁と見なして数えない [m]
static const float kWallHeight = 0.3f;
/// @brief 低い隣の高さの差は、これで打ち切る [m]
static const float kMaxDrop = 0.3f;
/// @brief まわりよりこれだけ高いと水が落ち始める高さと、とどまらない高さ [m]
static const float2 kDrainHeight = float2(0.08f, 0.14f);
/// @brief 傾きを測る幅 [テクセル]
static const int kSlopeStep = 2;
/// @brief 円のまわりの点の数
static const uint kBasinDirections = 12;

float LoadHeight(uint slot, int2 position)
{
    return gSource[RainWorkIndex(slot, uint2(position))];
}

/// @brief 円の上の点の高さの平均から、自分の高さを引いた値 [m]
float AverageRise(uint slot, int2 position, float height, float radius)
{
    float sum = 0.0f;
    float count = 0.0f;
    for (uint i = 0; i < kBasinDirections; ++i)
    {
        float2 direction;
        sincos(6.2831853f * (float)i / (float)kBasinDirections, direction.y, direction.x);
        const float rise = LoadHeight(slot, position + (int2)round(direction * radius)) - height;
        if (rise <= kWallHeight)
        {
            sum += max(rise, -kMaxDrop);
            count += 1.0f;
        }
    }
    return count > 0.0f ? sum / count : 0.0f;
}

/// @brief 軸の向きの傾き（段差の横でも、平らな側の傾きを取る）
float AxisSlope(uint slot, int2 position, int2 axis, float height)
{
    const float forward = abs(LoadHeight(slot, position + axis * kSlopeStep) - height);
    const float backward = abs(LoadHeight(slot, position - axis * kSlopeStep) - height);
    return min(forward, backward) * kRainMapTexelsPerMeter / (float)kSlopeStep;
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint slot = dispatchThreadId.z;
    const int2 position = int2(dispatchThreadId.xy) + (int)kRainMapTileMargin;
    const float height = LoadHeight(slot, position);
    const float basin = 0.5f * (AverageRise(slot, position, height, kBasinRadius.x)
        + AverageRise(slot, position, height, kBasinRadius.y));
    const float slope = length(float2(AxisSlope(slot, position, int2(1, 0), height),
        AxisSlope(slot, position, int2(0, 1), height)));
    const float hold = (1.0f - smoothstep(kRainFlatSlope.x, kRainFlatSlope.y, slope))
        * (1.0f - smoothstep(kDrainHeight.x, kDrainHeight.y, -basin));

    const uint2 texel = uint2(RainTileOrigin(slot) + int2(dispatchThreadId.xy)) & (kRainMapResolution - 1);
    gRainMapOutput[texel] = height;
    gRainGroundOutput[texel] = float2(basin / kRainGroundBasinScale * 0.5f + 0.5f, hold);
}
