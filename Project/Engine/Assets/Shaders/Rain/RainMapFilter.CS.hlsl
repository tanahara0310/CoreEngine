// ============================================================
// 雨の地図 2：幅 1m に満たない物を消す
// 半径 0.5m の範囲の小さい値を取ってから、大きい値を取る。縦と横を分けて、合わせて 4 回通す。
// ============================================================

#include "../Include/Rain/RainMapUpdate.hlsli"

StructuredBuffer<float> gSource : register(t0);
RWStructuredBuffer<float> gHeights : register(u0);

/// @brief 値を集める半径 [テクセル]（2 回分が kRainMapTileMargin に収まること）
static const int kFilterRadius = 4;

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const int2 position = int2(dispatchThreadId.xy);
    float height = gSource[RainWorkIndex(dispatchThreadId.z, uint2(position))];
    for (int offset = -kFilterRadius; offset <= kFilterRadius; ++offset)
    {
        const int2 neighbor = clamp(position + offset * gFilterStep, 0, (int)kRainMapWorkSize - 1);
        const float neighborHeight = gSource[RainWorkIndex(dispatchThreadId.z, uint2(neighbor))];
        height = gFilterMax != 0 ? max(height, neighborHeight) : min(height, neighborHeight);
    }
    gHeights[RainWorkIndex(dispatchThreadId.z, dispatchThreadId.xy)] = height;
}
