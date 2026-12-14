#include "Particle.hlsli"
#include "FogForward.hlsli"

//SRVのregisterはt0
Texture2D<float32_t4> gTexture : register(t0);
//Samplerのregisterはs0
SamplerState gSampler : register(s0);

// フォグ。C++ 側は「減衰のみ」バリアントを差す（BaseParticleRenderer::BindFogResources）。
// 粒の色は透過率で減らすだけにする（内散乱は足さない）。
// 合成なしの粒には、C++ 側が「何もしない」バリアントを差す
ConstantBuffer<FogParameters> gFog : register(b0);

struct PixelShaderOutput
{
    float32_t4 color : SV_TARGET0;
};

/// @brief テクスチャと粒の色を掛けた色（透明なら捨てる）
float32_t4 SampleParticleColor(VertexShaderOutput input)
{
    float32_t4 finalColor = gTexture.Sample(gSampler, input.texcoord) * input.color;
    if (finalColor.a == 0.0f)
    {
        discard;
    }
    return finalColor;
}

/// @brief 合成なし・加算・減算・スクリーン：アルファを掛けた色とアルファ 1 を出す
PixelShaderOutput main(VertexShaderOutput input)
{
    float32_t4 finalColor = SampleParticleColor(input);

    PixelShaderOutput output;
    output.color.rgb = ApplyForwardFog(gFog, input.worldPosition, finalColor.rgb * finalColor.a);
    output.color.a = 1.0f;
    return output;
}

/// @brief アルファ：色とアルファをそのまま出す（下の色をアルファの割合で残す）
PixelShaderOutput mainAlpha(VertexShaderOutput input)
{
    float32_t4 finalColor = SampleParticleColor(input);

    PixelShaderOutput output;
    output.color.rgb = ApplyForwardFog(gFog, input.worldPosition, finalColor.rgb);
    output.color.a = finalColor.a;
    return output;
}

/// @brief 乗算：透明な所ほど白に寄せる（下の色を変えない）
PixelShaderOutput mainMultiply(VertexShaderOutput input)
{
    float32_t4 finalColor = SampleParticleColor(input);

    PixelShaderOutput output;
    output.color.rgb = lerp(float32_t3(1.0f, 1.0f, 1.0f), finalColor.rgb, finalColor.a);
    output.color.a = 1.0f;
    return output;
}
