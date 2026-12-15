// Generated from Application/Assets/Materials/Vfx/Action/Act_FlameTrail.shadergraph. Changes are overwritten when the graph is saved.
#include "ParticleSurface.hlsli"
#include "ShaderGraphLibrary.hlsli"

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    // 6 Particle Color
    float4 n6_RGBA = IN.particleColor;
    float3 n6_RGB = IN.particleColor.rgb;
    float n6_A = IN.particleColor.a;
    // 2 UV
    float2 n2_Out = IN.uv;
    // 5 Sample Texture 2D
    float4 n5_RGBA = gTexture.Sample(gSampler, n2_Out);
    float n5_R = n5_RGBA.r;
    float n5_G = n5_RGBA.g;
    float n5_B = n5_RGBA.b;
    float n5_A = n5_RGBA.a;
    // 21 Multiply
    float n21_Out = (n5_A * 1.45f);
    // 7 Multiply
    float2 n7_Out = (n2_Out * float2(2.2f, 2.6f));
    // 3 Time
    float n3_Time = IN.time;
    float n3_SineTime = sin(IN.time);
    float n3_CosineTime = cos(IN.time);
    float n3_DeltaTime = IN.deltaTime;
    float n3_UnscaledTime = IN.unscaledTime;
    // 4 Combine
    float4 n4_RGBA = float4(n3_Time, n3_Time, 0.0f, 0.0f);
    float3 n4_RGB = n4_RGBA.rgb;
    float2 n4_RG = n4_RGBA.rg;
    // 8 Multiply
    float2 n8_Out = (n4_RG * float2(2.6f, 0.9f));
    // 10 Add
    float2 n10_Out = (n7_Out + n8_Out);
    // 9 Gradient Noise
    float n9_Out = SG_GradientNoise(n10_Out, 2.0f);
    // 15 Multiply
    float n15_Out = (n9_Out * 0.62f);
    // 11 Multiply
    float2 n11_Out = (n2_Out * float2(4.6f, 5.2f));
    // 12 Multiply
    float2 n12_Out = (n4_RG * float2(4.4f, -1.3f));
    // 14 Add
    float2 n14_Out = (n11_Out + n12_Out);
    // 13 Gradient Noise
    float n13_Out = SG_GradientNoise(n14_Out, 2.0f);
    // 16 Multiply
    float n16_Out = (n13_Out * 0.38f);
    // 17 Add
    float n17_Out = (n15_Out + n16_Out);
    // 18 Split
    float n18_R = (n2_Out).x;
    float n18_G = (n2_Out).y;
    float n18_B = 0.0f;
    float n18_A = 0.0f;
    // 19 Multiply
    float n19_Out = (n18_R * 0.9f);
    // 20 Add
    float n20_Out = (n19_Out + 0.62f);
    // 22 Multiply
    float n22_Out = (n17_Out * n20_Out);
    // 23 Subtract
    float n23_Out = (n21_Out - n22_Out);
    // 24 Saturate
    float n24_Out = saturate(n23_Out);
    // 26 Multiply
    float n26_Out = (n24_Out * n24_Out);
    // 27 Combine
    float4 n27_RGBA = float4(n26_Out, n26_Out, n26_Out, 0.0f);
    float3 n27_RGB = n27_RGBA.rgb;
    float2 n27_RG = n27_RGBA.rg;
    // 25 Lerp
    float3 n25_Out = lerp(float3(0.5f, 0.05f, 0.006f), float3(1.7f, 0.72f, 0.2f), n27_RGB);
    // 28 Multiply
    float3 n28_Out = (n6_RGB * n25_Out);
    // 29 Smoothstep
    float n29_Out = smoothstep(0.02f, 0.4f, n24_Out);
    // 30 Multiply
    float n30_Out = (n29_Out * n6_A);

    OUT.color = n28_Out;
    OUT.alpha = n30_Out;
}
