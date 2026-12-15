// Generated from Application/Assets/Materials/Vfx/Gallery/Gal_Reveal.shadergraph. Changes are overwritten when the graph is saved.
#include "ParticleSurface.hlsli"
#include "ShaderGraphLibrary.hlsli"

#include "GalleryVfx.hlsli"

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    // 8 Particle Color
    float4 n8_RGBA = IN.particleColor;
    float3 n8_RGB = IN.particleColor.rgb;
    float n8_A = IN.particleColor.a;
    // 3 UV
    float2 n3_Out = IN.uv;
    // 2 Sample Texture 2D
    float4 n2_RGBA = gTexture.Sample(gSampler, n3_Out);
    float n2_R = n2_RGBA.r;
    float n2_G = n2_RGBA.g;
    float n2_B = n2_RGBA.b;
    float n2_A = n2_RGBA.a;
    // 9 Multiply
    float3 n9_Out = (n8_RGB * float3(1.0f, 1.0f, 1.0f));
    // 4 Particle Custom
    float n4_Custom1 = IN.custom.x;
    float n4_Custom2 = IN.custom.y;
    // 5 Custom Function
    float n5_Show = 0.0f;
    float n5_Edge = 0.0f;
    RadialReveal_float(n3_Out, n4_Custom1, n4_Custom2, 0.3f, n5_Show, n5_Edge);
    // 6 Multiply
    float n6_Out = (n5_Edge * 5.0f);
    // 7 Add
    float n7_Out = (n6_Out + 1.0f);
    // 10 Multiply
    float3 n10_Out = (n9_Out * ((float3)(n7_Out)));
    // 11 Multiply
    float n11_Out = (n2_A * n5_Show);
    // 12 Multiply
    float n12_Out = (n11_Out * n8_A);

    OUT.color = n10_Out;
    OUT.alpha = n12_Out;
}
