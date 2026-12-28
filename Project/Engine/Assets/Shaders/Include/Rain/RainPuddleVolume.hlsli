#ifndef RAIN_PUDDLE_VOLUME_HLSLI
#define RAIN_PUDDLE_VOLUME_HLSLI

/// @brief 水たまりの量を変える箱（CPU 側 Graphics/Rain/RainGpuTypes.h の PuddleVolume と一致させること）
struct PuddleVolume
{
    float3 center;   // 箱の中心
    float amount;    // 水たまりの量に掛ける倍率
    float3 axisX;    // 箱の横の向き（長さ 1）
    float pad0_;
    float3 axisY;    // 箱の縦の向き（長さ 1）
    float pad1_;
    float3 axisZ;    // 箱の奥の向き（長さ 1）
    float pad2_;
    float3 halfSize; // 箱の半分の大きさ [m]
    float pad3_;
};

#endif // RAIN_PUDDLE_VOLUME_HLSLI
