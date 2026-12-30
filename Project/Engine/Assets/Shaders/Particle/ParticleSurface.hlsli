// ParticleSurface.hlsli
// 板ポリの粒の材質を Surface() で決める（シェーダーグラフの Particle の出口）。
// 使う側は Surface() を 1 つ書く。OUT には何もしないときに描かれる色（テクスチャ × 粒の色）が入っている。
// 頂点シェーダはエンジンの Particle.VS.hlsl。
// 入口は main（合成なし・加算・減算・スクリーン）・mainAlpha（アルファ）・mainMultiply（乗算）と、
// シェーダーグラフのプレビューの ParticlePreviewVertexMain・ParticlePreviewMain。
// 材質の値は b10、テクスチャは t11 から。
#ifndef PARTICLE_SURFACE_HLSLI
#define PARTICLE_SURFACE_HLSLI

#include "ParticlePixel.hlsli"
#include "../Include/Common/SceneColor.hlsli"

SamplerState gPointSampler : register(s1); ///< 最も近い画素・繰り返し
SamplerState gClampSampler : register(s2); ///< 線形・端で止める

/// @brief Surface() が読む粒の値
struct ParticleInput
{
    float2 uv; ///< 板の UV（0〜1・左上が原点。連番の絵のコマを当てる前）
    float4 defaultColor; ///< 何もしないときの色（連番の絵のコマを混ぜたテクスチャ × 粒の色）
    float4 particleColor; ///< 粒の色（寿命で変わる色を掛けた後）
    float lifeRatio; ///< 寿命の割合（生まれたとき 0・消えるとき 1）
    float age; ///< 生まれてからの時間（秒）
    float4 random; ///< 粒ごとの乱数（0〜1 を 4 つ。粒が生きている間は変わらない）
    float2 custom; ///< 放出元の 2 本の曲線の今の値
    float2 flipbookUV; ///< 連番の絵の今のコマの UV
    float2 flipbookNextUV; ///< 連番の絵の次のコマの UV
    float flipbookBlend; ///< 次のコマを混ぜる割合（0〜1）
    float2 textureSize; ///< 放出元のテクスチャの大きさ（px）
    float3 positionWS; ///< ワールドの位置
    float2 screenPosition; ///< 画面の位置（px）
    float screenDepth; ///< この面の深度の値（0〜1）
    float time; ///< 起動からの時間（秒）
    float unscaledTime; ///< 時間の倍率を掛けない時間（秒）
    float deltaTime; ///< 前のフレームからの時間（秒）
};

/// @brief Surface() が決める色
struct ParticleOutput
{
    float3 color; ///< 色（リニア・1 を超えてよい）
    float alpha; ///< 不透明さ（0〜1）
};

void Surface(ParticleInput IN, inout ParticleOutput OUT);

/// @brief 粒の乱数 1 つから、0〜1 の乱数を 4 つ作る
float4 ParticleRandom4(float seed)
{
    float4 q = frac(float4(seed, seed + 0.25f, seed + 0.5f, seed + 0.75f) * float4(443.897f, 441.423f, 437.195f, 444.129f));
    q += dot(q, q.wzxy + 19.19f);
    return frac((q.xxyz + q.yzzw) * q.zywx);
}

/// @brief Surface() へ渡す値を詰める
ParticleInput MakeParticleInput(VertexShaderOutput input, float time, float unscaledTime, float deltaTime)
{
    uint width;
    uint height;
    gTexture.GetDimensions(width, height);

    ParticleInput IN;
    IN.uv = input.quadTexcoord;
    IN.particleColor = input.color;
    IN.defaultColor = SampleParticleTexture(input) * input.color;
    IN.lifeRatio = input.life.x;
    IN.age = input.life.y;
    IN.random = ParticleRandom4(input.life.z);
    IN.custom = input.custom;
    IN.flipbookUV = input.texcoord;
    IN.flipbookNextUV = input.nextTexcoord;
    IN.flipbookBlend = input.frameBlend;
    IN.textureSize = float2(width, height);
    IN.positionWS = input.worldPosition;
    IN.screenPosition = input.position.xy;
    IN.screenDepth = input.position.z;
    IN.time = time;
    IN.unscaledTime = unscaledTime;
    IN.deltaTime = deltaTime;
    return IN;
}

/// @brief Surface() で決めた色とアルファ
float4 ParticleSurfaceColor(VertexShaderOutput input, float time, float unscaledTime, float deltaTime)
{
    const ParticleInput IN = MakeParticleInput(input, time, unscaledTime, deltaTime);
    ParticleOutput OUT;
    OUT.color = IN.defaultColor.rgb;
    OUT.alpha = IN.defaultColor.a;
    Surface(IN, OUT);
    return float4(OUT.color, saturate(OUT.alpha));
}

/// @brief 描く色（柔らかさで薄め、透明なら捨てる）
float4 ParticleMaterialColor(VertexShaderOutput input)
{
    return FinishParticleColor(input,
        ParticleSurfaceColor(input, gParticleDraw.time, gParticleDraw.unscaledTime, gParticleDraw.deltaTime));
}

/// @brief 合成なし・加算・減算・スクリーン
PixelShaderOutput main(VertexShaderOutput input)
{
    return ParticleOutputPremultiplied(input, ParticleMaterialColor(input));
}

/// @brief アルファ
PixelShaderOutput mainAlpha(VertexShaderOutput input)
{
    return ParticleOutputAlpha(input, ParticleMaterialColor(input));
}

/// @brief 乗算
PixelShaderOutput mainMultiply(VertexShaderOutput input)
{
    return ParticleOutputMultiply(ParticleMaterialColor(input));
}

// ===== シェーダーグラフのプレビュー（スプライトのプレビューと同じ板と値で描く） =====

/// @brief プレビューの粒の寿命（秒。寿命の割合はこの長さで 0 から 1 へ繰り返す）
static const float kParticlePreviewLifetime = 2.0f;

/// @brief プレビューの板の変換（C++ の SpriteRenderer::TransformationMatrix と一致させる）
struct ParticlePreviewTransform
{
    float4x4 WVP;
    float4x4 World;
};

/// @brief プレビューの値（C++ の SpriteDrawData と一致させる）
struct ParticlePreviewDraw
{
    float4 color;
    float4x4 uvTransform;
    float2 textureSize;
    float time;
    float unscaledTime;
    float deltaTime;
    uint filterMode;
    float2 padding;
};

ConstantBuffer<ParticlePreviewTransform> gSpriteTransform : register(b3);
ConstantBuffer<ParticlePreviewDraw> gSpriteDraw : register(b4);

struct ParticlePreviewVertexInput
{
    float4 position : POSITION0;
    float2 texcoord : TEXCOORD0;
    float3 normal : NORMAL0;
};

/// @brief プレビューの頂点（寿命の割合と 2 本の曲線の値は時間で 0 から 1 へ繰り返す）
VertexShaderOutput ParticlePreviewVertexMain(ParticlePreviewVertexInput input)
{
    const float lifeRatio = frac(gSpriteDraw.time / kParticlePreviewLifetime);

    VertexShaderOutput output;
    output.position = mul(input.position, gSpriteTransform.WVP);
    output.texcoord = input.texcoord;
    output.normal = float3(0.0f, 0.0f, -1.0f);
    output.color = gSpriteDraw.color;
    output.worldPosition = input.position.xyz;
    output.nextTexcoord = input.texcoord;
    output.frameBlend = 0.0f;
    output.quadTexcoord = input.texcoord;
    output.life = float4(lifeRatio, lifeRatio * kParticlePreviewLifetime, 0.5f, 0.0f);
    output.custom = float2(lifeRatio, lifeRatio);
    output.light = float3(1.0f, 1.0f, 1.0f);
    return output;
}

/// @brief プレビューの色
float4 ParticlePreviewMain(VertexShaderOutput input) : SV_TARGET0
{
    return ParticleSurfaceColor(input, gSpriteDraw.time, gSpriteDraw.unscaledTime, gSpriteDraw.deltaTime);
}

#endif // PARTICLE_SURFACE_HLSLI
