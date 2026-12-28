#ifndef RAIN_RANDOM_HLSLI
#define RAIN_RANDOM_HLSLI

/// @brief 4 つの整数から決まる、4 つの乱数 [0,1)
float4 RainRandom(uint4 seed)
{
    uint4 v = seed * 1664525u + 1013904223u;
    v.x += v.y * v.w;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v.w += v.y * v.z;
    v ^= v >> 16u;
    v.x += v.y * v.w;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v.w += v.y * v.z;
    return (float4)(v >> 8) / 16777216.0f;
}

#endif // RAIN_RANDOM_HLSLI
