// Generated from Application/Assets/Materials/Vfx/Showcase/Fx_LightPillar.shadergraph. Changes are overwritten when the graph is saved.
#include "ParticleSurface.hlsli"
#include "ShaderGraphLibrary.hlsli"

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    // 5 Particle Color
    float4 n5_RGBA = IN.particleColor;
    float3 n5_RGB = IN.particleColor.rgb;
    float n5_A = IN.particleColor.a;
    // 2 UV
    float2 n2_Out = IN.uv;
    // 7 Multiply
    float2 n7_Out = (n2_Out * float2(3.0f, 0.8f));
    // 3 Time
    float n3_Time = IN.time;
    float n3_SineTime = sin(IN.time);
    float n3_CosineTime = cos(IN.time);
    float n3_DeltaTime = IN.deltaTime;
    float n3_UnscaledTime = IN.unscaledTime;
    // 8 Multiply
    float n8_Out = (n3_Time * -1.8f);
    // 9 Combine
    float4 n9_RGBA = float4(0.0f, n8_Out, 0.0f, 0.0f);
    float3 n9_RGB = n9_RGBA.rgb;
    float2 n9_RG = n9_RGBA.rg;
    // 10 Add
    float2 n10_Out = (n7_Out + n9_RG);
    // 11 Gradient Noise
    float n11_Out = SG_GradientNoise(n10_Out, 6.0f);
    // 17 Multiply
    float n17_Out = (n11_Out * 0.6f);
    // 12 Multiply
    float2 n12_Out = (n2_Out * float2(6.0f, 0.5f));
    // 13 Multiply
    float n13_Out = (n3_Time * -3.1f);
    // 14 Combine
    float4 n14_RGBA = float4(0.0f, n13_Out, 0.0f, 0.0f);
    float3 n14_RGB = n14_RGBA.rgb;
    float2 n14_RG = n14_RGBA.rg;
    // 15 Add
    float2 n15_Out = (n12_Out + n14_RG);
    // 16 Gradient Noise
    float n16_Out = SG_GradientNoise(n15_Out, 9.0f);
    // 18 Multiply
    float n18_Out = (n16_Out * 0.4f);
    // 19 Add
    float n19_Out = (n17_Out + n18_Out);
    // 29 Lerp
    float n29_Out = lerp(0.85f, 1.3f, n19_Out);
    // 30 Multiply
    float3 n30_Out = (n5_RGB * ((float3)(n29_Out)));
    // 6 Sample Texture 2D
    float4 n6_RGBA = gTexture.Sample(gSampler, n2_Out);
    float n6_R = n6_RGBA.r;
    float n6_G = n6_RGBA.g;
    float n6_B = n6_RGBA.b;
    float n6_A = n6_RGBA.a;
    // 20 Lerp
    float n20_Out = lerp(0.35f, 1.35f, n19_Out);
    // 26 Multiply
    float n26_Out = (n6_A * n20_Out);
    // 4 Particle Custom
    float n4_Custom1 = IN.custom.x;
    float n4_Custom2 = IN.custom.y;
    // 21 Split
    float n21_R = (n2_Out).x;
    float n21_G = (n2_Out).y;
    float n21_B = 0.0f;
    float n21_A = 0.0f;
    // 22 One Minus
    float n22_Out = (1.0f - n21_G);
    // 23 Subtract
    float n23_Out = (n4_Custom1 - n22_Out);
    // 24 Multiply
    float n24_Out = (n23_Out * 6.0f);
    // 25 Saturate
    float n25_Out = saturate(n24_Out);
    // 27 Multiply
    float n27_Out = (n26_Out * n25_Out);
    // 28 Multiply
    float n28_Out = (n27_Out * n5_A);

    OUT.color = n30_Out;
    OUT.alpha = n28_Out;
}
