// Generated from Application/Assets/Materials/Vfx/Vfx_SlashFlow.shadergraph. Changes are overwritten when the graph is saved.
#include "ParticleSurface.hlsli"
#include "ShaderGraphLibrary.hlsli"

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    // 13 Particle Color
    float4 n13_RGBA = IN.particleColor;
    float3 n13_RGB = IN.particleColor.rgb;
    float n13_A = IN.particleColor.a;
    // 2 UV
    float2 n2_Out = IN.uv;
    // 3 Time
    float n3_Time = IN.time;
    float n3_SineTime = sin(IN.time);
    float n3_CosineTime = cos(IN.time);
    float n3_DeltaTime = IN.deltaTime;
    float n3_UnscaledTime = IN.unscaledTime;
    // 4 Multiply
    float n4_Out = (n3_Time * -2.5f);
    // 5 Combine
    float4 n5_RGBA = float4(n4_Out, 0.0f, 0.0f, 0.0f);
    float3 n5_RGB = n5_RGBA.rgb;
    float2 n5_RG = n5_RGBA.rg;
    // 6 Add
    float2 n6_Out = (n2_Out + n5_RG);
    // 7 Multiply
    float2 n7_Out = (n6_Out * float2(1.5f, 7.0f));
    // 8 Simple Noise
    float n8_Out = SG_SimpleNoise(n7_Out, 6.0f);
    // 15 Lerp
    float n15_Out = lerp(0.4f, 1.2f, n8_Out);
    // 16 Multiply
    float3 n16_Out = (n13_RGB * ((float3)(n15_Out)));
    // 9 Sample Texture 2D
    float4 n9_RGBA = gTexture.Sample(gSampler, n2_Out);
    float n9_R = n9_RGBA.r;
    float n9_G = n9_RGBA.g;
    float n9_B = n9_RGBA.b;
    float n9_A = n9_RGBA.a;
    // 10 Particle Custom
    float n10_Custom1 = IN.custom.x;
    float n10_Custom2 = IN.custom.y;
    // 11 Step
    float n11_Out = step(n10_Custom1, n8_Out);
    // 12 Multiply
    float n12_Out = (n9_A * n11_Out);
    // 14 Multiply
    float n14_Out = (n12_Out * n13_A);

    OUT.color = n16_Out;
    OUT.alpha = n14_Out;
}
