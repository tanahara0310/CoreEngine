// Generated from Application/Assets/Materials/Vfx/Gallery/Gal_Lens.shadergraph. Changes are overwritten when the graph is saved.
#include "ParticleSurface.hlsli"
#include "ShaderGraphLibrary.hlsli"

#include "GalleryVfx.hlsli"

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    // 2 UV
    float2 n2_Out = IN.uv;
    // 3 Screen Position
    float2 n3_Out = IN.screenPosition;
    // 4 Screen
    float n4_Width = SceneScreenSize().x;
    float n4_Height = SceneScreenSize().y;
    float2 n4_TexelSize = (1.0f / SceneScreenSize());
    // 5 Multiply
    float2 n5_Out = (n3_Out * n4_TexelSize);
    // 6 Particle Custom
    float n6_Custom1 = IN.custom.x;
    float n6_Custom2 = IN.custom.y;
    // 7 Custom Function
    float2 n7_SceneUV = float2(0.0f, 0.0f);
    float n7_Mask = 0.0f;
    LensPull_float(n2_Out, n5_Out, n4_TexelSize, n6_Custom1, n7_SceneUV, n7_Mask);
    // 8 Scene Color
    float3 n8_Out = SceneColorSample(n7_SceneUV);
    // 9 Particle Color
    float4 n9_RGBA = IN.particleColor;
    float3 n9_RGB = IN.particleColor.rgb;
    float n9_A = IN.particleColor.a;
    // 10 Multiply
    float3 n10_Out = (n8_Out * n9_RGB);
    // 11 Multiply
    float n11_Out = (n7_Mask * n9_A);

    OUT.color = n10_Out;
    OUT.alpha = n11_Out;
}
