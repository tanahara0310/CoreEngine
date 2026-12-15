// Generated from Application/Assets/Materials/Vfx/Vfx_Shockwave.shadergraph. Changes are overwritten when the graph is saved.
#include "ParticleSurface.hlsli"
#include "ShaderGraphLibrary.hlsli"

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    // 14 Particle Color
    float4 n14_RGBA = IN.particleColor;
    float3 n14_RGB = IN.particleColor.rgb;
    float n14_A = IN.particleColor.a;
    // 2 UV
    float2 n2_Out = IN.uv;
    // 3 Subtract
    float2 n3_Out = (n2_Out - float2(0.5f, 0.5f));
    // 4 Length
    float n4_Out = length(n3_Out);
    // 5 Multiply
    float n5_Out = (n4_Out * 2.0f);
    // 6 Subtract
    float n6_Out = (n5_Out - 0.82f);
    // 7 Absolute
    float n7_Out = abs(n6_Out);
    // 8 Particle Life
    float n8_LifeRatio = IN.lifeRatio;
    float n8_Age = IN.age;
    // 9 Lerp
    float n9_Out = lerp(0.32f, 0.04f, n8_LifeRatio);
    // 10 Divide
    float n10_Out = (n7_Out / n9_Out);
    // 11 One Minus
    float n11_Out = (1.0f - n10_Out);
    // 12 Saturate
    float n12_Out = saturate(n11_Out);
    // 13 Multiply
    float n13_Out = (n12_Out * n12_Out);
    // 15 Multiply
    float n15_Out = (n13_Out * n14_A);

    OUT.color = n14_RGB;
    OUT.alpha = n15_Out;
}
