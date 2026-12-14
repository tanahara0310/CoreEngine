// Generated from Application/Assets/Materials/Vfx_ParticleDistort.shadergraph. Changes are overwritten when the graph is saved.
// property strength Float range 0.0f 0.2f
// property noiseScale Float
#include "ParticleSurface.hlsli"
#include "ShaderGraphLibrary.hlsli"

struct GraphProperties
{
    float strength;
    float noiseScale;
};
ConstantBuffer<GraphProperties> gGraph : register(b10);

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    // 2 Screen Position
    float2 n2_Out = IN.screenPosition;
    // 3 Screen
    float n3_Width = SceneScreenSize().x;
    float n3_Height = SceneScreenSize().y;
    float2 n3_TexelSize = (1.0f / SceneScreenSize());
    // 4 Multiply
    float2 n4_Out = (n2_Out * n3_TexelSize);
    // 5 UV
    float2 n5_Out = IN.uv;
    // 6 Time
    float n6_Time = IN.time;
    float n6_SineTime = sin(IN.time);
    float n6_CosineTime = cos(IN.time);
    float n6_DeltaTime = IN.deltaTime;
    float n6_UnscaledTime = IN.unscaledTime;
    // 7 Add
    float2 n7_Out = (n5_Out + ((float2)(n6_Time)));
    // 8 Property
    float n8_Out = gGraph.noiseScale;
    // 9 Gradient Noise
    float n9_Out = SG_GradientNoise(n7_Out, n8_Out);
    // 12 Subtract
    float n12_Out = (n9_Out - 0.5f);
    // 10 Add
    float2 n10_Out = (n7_Out + float2(3.7f, 1.9f));
    // 11 Gradient Noise
    float n11_Out = SG_GradientNoise(n10_Out, n8_Out);
    // 13 Subtract
    float n13_Out = (n11_Out - 0.5f);
    // 14 Combine
    float4 n14_RGBA = float4(n12_Out, n13_Out, 0.0f, 0.0f);
    float3 n14_RGB = n14_RGBA.rgb;
    float2 n14_RG = n14_RGBA.rg;
    // 15 Sample Texture 2D
    float4 n15_RGBA = gTexture.Sample(gSampler, IN.uv);
    float n15_R = n15_RGBA.r;
    float n15_G = n15_RGBA.g;
    float n15_B = n15_RGBA.b;
    float n15_A = n15_RGBA.a;
    // 16 Particle Color
    float4 n16_RGBA = IN.particleColor;
    float3 n16_RGB = IN.particleColor.rgb;
    float n16_A = IN.particleColor.a;
    // 17 Multiply
    float n17_Out = (n15_A * n16_A);
    // 19 Multiply
    float2 n19_Out = (n14_RG * ((float2)(n17_Out)));
    // 18 Property
    float n18_Out = gGraph.strength;
    // 20 Multiply
    float2 n20_Out = (n19_Out * ((float2)(n18_Out)));
    // 21 Add
    float2 n21_Out = (n4_Out + n20_Out);
    // 22 Scene Color
    float3 n22_Out = SceneColorSample(n21_Out);

    OUT.color = n22_Out;
    OUT.alpha = n17_Out;
}
