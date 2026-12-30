#ifndef LIGHTING_HLSLI
#define LIGHTING_HLSLI

/// @brief ライト 1 つが面で返す光
struct LightingResult
{
    float3 diffuse;
    float3 specular;
};

#endif // LIGHTING_HLSLI
