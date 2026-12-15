#include "ParticlePixel.hlsli"

/// @brief テクスチャと粒の色を掛けた色（透明なら捨てる）
float32_t4 SampleParticleColor(VertexShaderOutput input)
{
    return FinishParticleColor(input, SampleParticleTexture(input) * input.color);
}

/// @brief 合成なし・加算・減算・スクリーン
PixelShaderOutput main(VertexShaderOutput input)
{
    return ParticleOutputPremultiplied(input, SampleParticleColor(input));
}

/// @brief アルファ
PixelShaderOutput mainAlpha(VertexShaderOutput input)
{
    return ParticleOutputAlpha(input, SampleParticleColor(input));
}

/// @brief 乗算
PixelShaderOutput mainMultiply(VertexShaderOutput input)
{
    return ParticleOutputMultiply(SampleParticleColor(input));
}
