// ParticlePixel.hlsli
// 板ポリの粒のピクセルシェーダの共通部分（Particle.PS.hlsl と ParticleSurface.hlsli）。
// テクスチャ・フォグ・描画ごとの値の宣言と、柔らかさ・ブレンドごとの出し方を持つ。
#ifndef PARTICLE_PIXEL_HLSLI
#define PARTICLE_PIXEL_HLSLI

#include "Particle.hlsli"
#include "FogForward.hlsli"
#include "../Include/Common/SceneDepth.hlsli"

// 放出元のテクスチャ
Texture2D<float32_t4> gTexture : register(t0);
// 線形・繰り返し
SamplerState gSampler : register(s0);

// フォグ。C++ 側は「減衰のみ」バリアントを差す（BaseParticleRenderer::BindFogResources）。
// 粒の色は透過率で減らすだけにする（内散乱は足さない）。
// 合成なしの粒には、C++ 側が「何もしない」バリアントを差す
ConstantBuffer<FogParameters> gFog : register(b0);

// 描画ごとの値（連番の絵・柔らかさ・時間）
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

/// @brief 連番の絵のコマを混ぜたテクスチャの色
float32_t4 SampleParticleTexture(VertexShaderOutput input)
{
    float32_t4 texel = gTexture.Sample(gSampler, input.texcoord);
    if (input.frameBlend > 0.0f)
    {
        texel = lerp(texel, gTexture.Sample(gSampler, input.nextTexcoord), input.frameBlend);
    }
    return texel;
}

/// @brief 柔らかさで薄めた色（透明なら捨てる）
float32_t4 FinishParticleColor(VertexShaderOutput input, float32_t4 color)
{
    color.a *= SoftParticleFade(input);
    if (color.a == 0.0f)
    {
        discard;
    }
    return color;
}

/// @brief 合成なし・加算・減算・スクリーン：アルファを掛けた色とアルファ 1 を出す
PixelShaderOutput ParticleOutputPremultiplied(VertexShaderOutput input, float32_t4 color)
{
    PixelShaderOutput output;
    output.color.rgb = ApplyForwardFog(gFog, input.worldPosition, color.rgb * input.light * color.a);
    output.color.a = 1.0f;
    return output;
}

/// @brief アルファ：色とアルファをそのまま出す（下の色をアルファの割合で残す）
PixelShaderOutput ParticleOutputAlpha(VertexShaderOutput input, float32_t4 color)
{
    PixelShaderOutput output;
    output.color.rgb = ApplyForwardFog(gFog, input.worldPosition, color.rgb * input.light);
    output.color.a = color.a;
    return output;
}

/// @brief 乗算：透明な所ほど白に寄せる（下の色を変えない）
PixelShaderOutput ParticleOutputMultiply(float32_t4 color)
{
    PixelShaderOutput output;
    output.color.rgb = lerp(float32_t3(1.0f, 1.0f, 1.0f), color.rgb, color.a);
    output.color.a = 1.0f;
    return output;
}

#endif // PARTICLE_PIXEL_HLSLI
