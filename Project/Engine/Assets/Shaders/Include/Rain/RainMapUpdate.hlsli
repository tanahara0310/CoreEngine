#ifndef RAIN_MAP_UPDATE_HLSLI
#define RAIN_MAP_UPDATE_HLSLI

// ============================================================
// 雨の地図を作り直す計算の定数と、作業用のバッファの並び
// ============================================================

#include "RainMapCommon.hlsli"

// CPU 側 Graphics/Rain/RainGpuTypes.h の MapUpdateConstants と一致させること
cbuffer RainMapUpdateConstants : register(b0)
{
    float2 gRainSlope;     // 1 m 上がるごとに、雨の筋が横へずれる量
    float gRayTopHeight;   // レイの始点の高さ [m]
    float gRayLength;      // レイの長さ [m]
    float3 gRainDirection; // 雨の落ちる向き（長さ 1）
    uint gInstanceMask;    // 当てる物の印
    int2 gFilterStep;      // 整える向きに 1 つ進む量
    uint gFilterMax;       // 1 = 大きい値を取る / 0 = 小さい値を取る
    uint gPad0_;
    int4 gTiles[16];       // 作り直す区画の番号（xy・zw に 1 つずつ）
};

/// @brief 区画の左下のテクセル
int2 RainTileOrigin(uint slot)
{
    const int4 pair = gTiles[slot / 2];
    return ((slot & 1u) != 0 ? pair.zw : pair.xy) * (int)kRainMapTileSize;
}

/// @brief 作業用のバッファの中の番号
uint RainWorkIndex(uint slot, uint2 position)
{
    return (slot * kRainMapWorkSize + position.y) * kRainMapWorkSize + position.x;
}

#endif // RAIN_MAP_UPDATE_HLSLI
