#include "Particle.hlsli"
#include "FogForward.hlsli"
#include "../Include/Common/SceneDepth.hlsli"

//SRVのregisterはt0
Texture2D<float32_t4> gTexture : register(t0);
//Samplerのregisterはs0
SamplerState gSampler : register(s0);

// フォグ。C++ 側は「減衰のみ」バリアントを差す（BaseParticleRenderer::BindFogResources）。
// 粒の色は透過率で減らすだけにする（内散乱は足さない）。
// 合成なしの粒には、C++ 側が「何もしない」バリアントを差す
ConstantBuffer<FogParameters> gFog : register(b0);

// 描画ごとの値（柔らかさ）
ConstantBuffer<ParticleDrawParams> gParticleDraw : register(b1);

struct PixelShaderOutput
{
    float32_t4 color : SV_TARGET0;
};

/// @brief 後ろの物との距離で薄める割合（柔らかさが 0 なら 1）
float32_t SoftParticleFade(VertexShaderOutput input)
{
    const float32_t softness = gParticleDraw.softness;
    if (softness <= 0.0f)
    {
        return 1.0f;
    }
    uint32_t width;
    uint32_t height;
    gSceneDepthTexture.GetDimensions(width, height);
    const int32_t2 size = int32_t2(width, height);
    const int32_t2 pixel = clamp(int32_t2(input.position.xy), int32_t2(0, 0), size - 1);
    const float32_t sceneEye = SceneDepthEye(gSceneDepthTexture.Load(int32_t3(pixel, 0)));
    const float32_t particleEye = SceneDepthEye(input.position.z);
    return saturate((sceneEye - particleEye) / softness);
}

/// @brief テクスチャと粒の色を掛けた色（透明なら捨てる）
float32_t4 SampleParticleColor(VertexShaderOutput input)
{
    float32_t4 texel = gTexture.Sample(gSampler, input.texcoord);
    if (input.frameBlend > 0.0f)
    {
        texel = lerp(texel, gTexture.Sample(gSampler, input.nextTexcoord), input.frameBlend);
    }
    float32_t4 finalColor = texel * input.color;
    finalColor.a *= SoftParticleFade(input);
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
