// Generated from Application/Assets/Materials/Vfx/Action/Act_BladeTrail.shadergraph. Changes are overwritten when the graph is saved.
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
    // 7 Multiply
    float2 n7_Out = (n2_Out * float2(0.8f, 9.0f));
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
    float2 n8_Out = (n4_RG * float2(1.6f, 0.0f));
    // 10 Add
    float2 n10_Out = (n7_Out + n8_Out);
    // 9 Gradient Noise
    float n9_Out = SG_GradientNoise(n10_Out, 2.2f);
    // 11 Lerp
    float n11_Out = lerp(0.25f, 1.5f, n9_Out);
    // 5 Sample Texture 2D
    float4 n5_RGBA = gTexture.Sample(gSampler, n2_Out);
    float n5_R = n5_RGBA.r;
    float n5_G = n5_RGBA.g;
    float n5_B = n5_RGBA.b;
    float n5_A = n5_RGBA.a;
    // 12 Multiply
    float n12_Out = (n5_R * 3.0f);
    // 13 Add
    float n13_Out = (n12_Out + 1.0f);
    // 14 Multiply
    float n14_Out = (n11_Out * n13_Out);
    // 15 Multiply
    float3 n15_Out = (n6_RGB * ((float3)(n14_Out)));
    // 16 Multiply
    float n16_Out = (n5_A * n6_A);

    OUT.color = n15_Out;
    OUT.alpha = n16_Out;
}
