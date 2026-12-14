// Generated from Application/Assets/Materials/Vfx/Vfx_MagicCircle.shadergraph. Changes are overwritten when the graph is saved.
// property runesTex Texture2D
// property spin Float
#include "ParticleSurface.hlsli"
#include "ShaderGraphLibrary.hlsli"

struct GraphProperties
{
    float spin;
};
ConstantBuffer<GraphProperties> gGraph : register(b10);

Texture2D<float4> runesTex : register(t11);

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    // 27 Particle Color
    float4 n27_RGBA = IN.particleColor;
    float3 n27_RGB = IN.particleColor.rgb;
    float n27_A = IN.particleColor.a;
    // 4 UV
    float2 n4_Out = IN.uv;
    // 5 Time
    float n5_Time = IN.time;
    float n5_SineTime = sin(IN.time);
    float n5_CosineTime = cos(IN.time);
    float n5_DeltaTime = IN.deltaTime;
    float n5_UnscaledTime = IN.unscaledTime;
    // 3 Property
    float n3_Out = gGraph.spin;
    // 6 Multiply
    float n6_Out = (n5_Time * n3_Out);
    // 7 Rotate
    float2 n7_Out = SG_Rotate(n4_Out, float2(0.5f, 0.5f), n6_Out);
    // 8 Sample Texture 2D
    float4 n8_RGBA = gTexture.Sample(gSampler, n7_Out);
    float n8_R = n8_RGBA.r;
    float n8_G = n8_RGBA.g;
    float n8_B = n8_RGBA.b;
    float n8_A = n8_RGBA.a;
    // 9 Polar Coordinates
    float2 n9_Out = SG_PolarCoordinates(n4_Out, float2(0.5f, 0.5f), 1.0f, 1.0f);
    // 10 Split
    float n10_R = (n9_Out).x;
    float n10_G = (n9_Out).y;
    float n10_B = 0.0f;
    float n10_A = 0.0f;
    // 11 Step
    float n11_Out = step(0.99f, n10_R);
    // 12 One Minus
    float n12_Out = (1.0f - n11_Out);
    // 13 Multiply
    float n13_Out = (n8_A * n12_Out);
    // 2 Property
    // 14 Multiply
    float n14_Out = (n10_G * 3.0f);
    // 15 Multiply
    float n15_Out = (n5_Time * -0.04f);
    // 16 Add
    float n16_Out = (n14_Out + n15_Out);
    // 17 Subtract
    float n17_Out = (n10_R - 0.74f);
    // 18 Divide
    float n18_Out = (n17_Out / 0.16f);
    // 19 Combine
    float4 n19_RGBA = float4(n16_Out, n18_Out, 0.0f, 0.0f);
    float3 n19_RGB = n19_RGBA.rgb;
    float2 n19_RG = n19_RGBA.rg;
    // 20 Sample Texture 2D
    float4 n20_RGBA = runesTex.Sample(gSampler, n19_RG);
    float n20_R = n20_RGBA.r;
    float n20_G = n20_RGBA.g;
    float n20_B = n20_RGBA.b;
    float n20_A = n20_RGBA.a;
    // 21 Step
    float n21_Out = step(0.74f, n10_R);
    // 22 Step
    float n22_Out = step(0.9f, n10_R);
    // 23 Subtract
    float n23_Out = (n21_Out - n22_Out);
    // 24 Multiply
    float n24_Out = (n20_A * n23_Out);
    // 25 Add
    float n25_Out = (n13_Out + n24_Out);
    // 26 Saturate
    float n26_Out = saturate(n25_Out);
    // 28 Multiply
    float n28_Out = (n26_Out * n27_A);

    OUT.color = n27_RGB;
    OUT.alpha = n28_Out;
}
