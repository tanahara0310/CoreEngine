// SurfaceTexture.hlsli
// 材質の絵を読む。超解像で小さく描くときは、細かい絵（小さい番号のミップ）を読む。
// SURFACE_TEXTURE_LOD_BIAS（ミップの段に足す値）は、この前に取り込む側が決める。
#ifndef SURFACE_TEXTURE_HLSLI
#define SURFACE_TEXTURE_HLSLI

#ifndef SURFACE_TEXTURE_LOD_BIAS
#define SURFACE_TEXTURE_LOD_BIAS 0.0f
#endif

/// @brief 材質の絵を読む（ピクセルシェーダだけで使える）
float4 SampleSurfaceTexture(Texture2D<float4> tex, SamplerState samplerState, float2 uv)
{
    return tex.SampleBias(samplerState, uv, SURFACE_TEXTURE_LOD_BIAS);
}

float SampleSurfaceTexture(Texture2D<float> tex, SamplerState samplerState, float2 uv)
{
    return tex.SampleBias(samplerState, uv, SURFACE_TEXTURE_LOD_BIAS);
}

/// @brief 絵の上での 1 画素分の動き（ddx・ddy）に掛ける値
float SurfaceTextureGradientScale()
{
    return exp2(SURFACE_TEXTURE_LOD_BIAS);
}

#endif // SURFACE_TEXTURE_HLSLI
