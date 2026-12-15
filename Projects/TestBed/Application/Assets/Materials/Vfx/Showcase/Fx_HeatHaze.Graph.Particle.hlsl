// Generated from Application/Assets/Materials/Vfx/Showcase/Fx_HeatHaze.shadergraph. Changes are overwritten when the graph is saved.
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
    // 4 Screen Position
    float2 n4_Out = IN.screenPosition;
    // 5 Screen
    float n5_Width = SceneScreenSize().x;
    float n5_Height = SceneScreenSize().y;
    float2 n5_TexelSize = (1.0f / SceneScreenSize());
    // 6 Multiply
    float2 n6_Out = (n4_Out * n5_TexelSize);
    // 7 UV
    float2 n7_Out = IN.uv;
    // 8 Time
    float n8_Time = IN.time;
    float n8_SineTime = sin(IN.time);
    float n8_CosineTime = cos(IN.time);
    float n8_DeltaTime = IN.deltaTime;
    float n8_UnscaledTime = IN.unscaledTime;
    // 9 Multiply
    float n9_Out = (n8_Time * -1.2f);
    // 10 Combine
    float4 n10_RGBA = float4(0.0f, n9_Out, 0.0f, 0.0f);
    float3 n10_RGB = n10_RGBA.rgb;
    float2 n10_RG = n10_RGBA.rg;
    // 11 Add
    float2 n11_Out = (n7_Out + n10_RG);
    // 3 Property
    float n3_Out = gGraph.noiseScale;
    // 12 Gradient Noise
    float n12_Out = SG_GradientNoise(n11_Out, n3_Out);
    // 15 Subtract
    float n15_Out = (n12_Out - 0.5f);
    // 13 Add
    float2 n13_Out = (n11_Out + float2(3.7f, 1.9f));
    // 14 Gradient Noise
    float n14_Out = SG_GradientNoise(n13_Out, n3_Out);
    // 16 Subtract
    float n16_Out = (n14_Out - 0.5f);
    // 17 Combine
    float4 n17_RGBA = float4(n15_Out, n16_Out, 0.0f, 0.0f);
    float3 n17_RGB = n17_RGBA.rgb;
    float2 n17_RG = n17_RGBA.rg;
    // 18 Sample Texture 2D
    float4 n18_RGBA = gTexture.Sample(gSampler, n7_Out);
    float n18_R = n18_RGBA.r;
    float n18_G = n18_RGBA.g;
    float n18_B = n18_RGBA.b;
    float n18_A = n18_RGBA.a;
    // 19 Particle Color
    float4 n19_RGBA = IN.particleColor;
    float3 n19_RGB = IN.particleColor.rgb;
    float n19_A = IN.particleColor.a;
    // 20 Multiply
    float n20_Out = (n18_A * n19_A);
    // 21 Multiply
    float2 n21_Out = (n17_RG * ((float2)(n20_Out)));
    // 2 Property
    float n2_Out = gGraph.strength;
    // 22 Multiply
    float2 n22_Out = (n21_Out * ((float2)(n2_Out)));
    // 23 Add
    float2 n23_Out = (n6_Out + n22_Out);
    // 24 Scene Color
    float3 n24_Out = SceneColorSample(n23_Out);

    OUT.color = n24_Out;
    OUT.alpha = n20_Out;
}
