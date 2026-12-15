// Generated from Application/Assets/Materials/Vfx/Gallery/Gal_Ice.shadergraph. Changes are overwritten when the graph is saved.
#include "ParticleSurface.hlsli"
#include "ShaderGraphLibrary.hlsli"

#include "GalleryVfx.hlsli"

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    // 3 UV
    float2 n3_Out = IN.uv;
    // 2 Flipbook
    float2 n2_UV = IN.flipbookUV;
    float2 n2_NextUV = IN.flipbookNextUV;
    float n2_Blend = IN.flipbookBlend;
    // 4 Particle Custom
    float n4_Custom1 = IN.custom.x;
    float n4_Custom2 = IN.custom.y;
    // 5 Custom Function
    float2 n5_SheetUV = float2(0.0f, 0.0f);
    float n5_Mask = 0.0f;
    IceSheetUV_float(n2_UV, n3_Out, n4_Custom1, n5_SheetUV, n5_Mask);
    // 6 Sample Texture 2D
    float4 n6_RGBA = gTexture.Sample(gSampler, n5_SheetUV);
    float n6_R = n6_RGBA.r;
    float n6_G = n6_RGBA.g;
    float n6_B = n6_RGBA.b;
    float n6_A = n6_RGBA.a;
    // 7 Screen Position
    float2 n7_Out = IN.screenPosition;
    // 8 Screen
    float n8_Width = SceneScreenSize().x;
    float n8_Height = SceneScreenSize().y;
    float2 n8_TexelSize = (1.0f / SceneScreenSize());
    // 9 Multiply
    float2 n9_Out = (n7_Out * n8_TexelSize);
    // 10 Custom Function
    float2 n10_SceneUV = float2(0.0f, 0.0f);
    IceRefract_float(n9_Out, n6_RGBA, n10_SceneUV);
    // 11 Scene Color
    float3 n11_Out = SceneColorSample(n10_SceneUV);
    // 14 Particle Color
    float4 n14_RGBA = IN.particleColor;
    float3 n14_RGB = IN.particleColor.rgb;
    float n14_A = IN.particleColor.a;
    // 12 Particle Life
    float n12_LifeRatio = IN.lifeRatio;
    float n12_Age = IN.age;
    // 13 Particle Random
    float4 n13_Out = IN.random;
    float n13_X = IN.random.x;
    float n13_Y = IN.random.y;
    float n13_Z = IN.random.z;
    float n13_W = IN.random.w;
    // 15 Custom Function
    float3 n15_Color = float3(0.0f, 0.0f, 0.0f);
    float n15_Alpha = 0.0f;
    IceShade_float(n3_Out, n6_RGBA, n11_Out, n14_RGB, n5_Mask, n4_Custom2, n12_LifeRatio, n13_X, n15_Color, n15_Alpha);
    // 16 Multiply
    float n16_Out = (n15_Alpha * n14_A);

    OUT.color = n15_Color;
    OUT.alpha = n16_Out;
}
