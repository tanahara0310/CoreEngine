// Generated from Application/Assets/Materials/Vfx/Showcase/Fx_RuneCircle.shadergraph. Changes are overwritten when the graph is saved.
#include "ParticleSurface.hlsli"
#include "ShaderGraphLibrary.hlsli"

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    // 20 Particle Color
    float4 n20_RGBA = IN.particleColor;
    float3 n20_RGB = IN.particleColor.rgb;
    float n20_A = IN.particleColor.a;
    // 4 Particle Custom
    float n4_Custom1 = IN.custom.x;
    float n4_Custom2 = IN.custom.y;
    // 2 UV
    float2 n2_Out = IN.uv;
    // 5 Polar Coordinates
    float2 n5_Out = SG_PolarCoordinates(n2_Out, float2(0.5f, 0.5f), 1.0f, 1.0f);
    // 6 Split
    float n6_R = (n5_Out).x;
    float n6_G = (n5_Out).y;
    float n6_B = 0.0f;
    float n6_A = 0.0f;
    // 7 Add
    float n7_Out = (n6_G + 0.5f);
    // 8 Subtract
    float n8_Out = (n4_Custom1 - n7_Out);
    // 11 Absolute
    float n11_Out = abs(n8_Out);
    // 12 Multiply
    float n12_Out = (n11_Out * 9.0f);
    // 13 One Minus
    float n13_Out = (1.0f - n12_Out);
    // 14 Saturate
    float n14_Out = saturate(n13_Out);
    // 15 Step
    float n15_Out = step(0.999f, n4_Custom1);
    // 16 One Minus
    float n16_Out = (1.0f - n15_Out);
    // 17 Multiply
    float n17_Out = (n14_Out * n16_Out);
    // 24 Multiply
    float n24_Out = (n17_Out * 5.0f);
    // 25 Add
    float n25_Out = (n24_Out + 1.0f);
    // 26 Multiply
    float3 n26_Out = (n20_RGB * ((float3)(n25_Out)));
    // 3 Sample Texture 2D
    float4 n3_RGBA = gTexture.Sample(gSampler, n2_Out);
    float n3_R = n3_RGBA.r;
    float n3_G = n3_RGBA.g;
    float n3_B = n3_RGBA.b;
    float n3_A = n3_RGBA.a;
    // 9 Multiply
    float n9_Out = (n8_Out * 40.0f);
    // 10 Saturate
    float n10_Out = saturate(n9_Out);
    // 21 Multiply
    float n21_Out = (n3_A * n10_Out);
    // 18 Step
    float n18_Out = step(0.995f, n6_R);
    // 19 One Minus
    float n19_Out = (1.0f - n18_Out);
    // 22 Multiply
    float n22_Out = (n21_Out * n19_Out);
    // 23 Multiply
    float n23_Out = (n22_Out * n20_A);

    OUT.color = n26_Out;
    OUT.alpha = n23_Out;
}
