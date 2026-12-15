// Generated from Application/Assets/Materials/Vfx/Gallery/Gal_WaterTube.shadergraph. Changes are overwritten when the graph is saved.
#include "ParticleSurface.hlsli"
#include "ShaderGraphLibrary.hlsli"

#include "GalleryVfx.hlsli"

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    // 2 UV
    float2 n2_Out = IN.uv;
    // 3 Time
    float n3_Time = IN.time;
    float n3_SineTime = sin(IN.time);
    float n3_CosineTime = cos(IN.time);
    float n3_DeltaTime = IN.deltaTime;
    float n3_UnscaledTime = IN.unscaledTime;
    // 4 Particle Custom
    float n4_Custom1 = IN.custom.x;
    float n4_Custom2 = IN.custom.y;
    // 5 Particle Color
    float4 n5_RGBA = IN.particleColor;
    float3 n5_RGB = IN.particleColor.rgb;
    float n5_A = IN.particleColor.a;
    // 6 Custom Function
    float3 n6_Color = float3(0.0f, 0.0f, 0.0f);
    float n6_Alpha = 0.0f;
    WaterTube_float(n2_Out, n3_Time, n4_Custom1, n4_Custom2, n5_RGB, float3(0.34f, 0.48f, 0.56f), n6_Color, n6_Alpha);
    // 7 Multiply
    float n7_Out = (n6_Alpha * n5_A);

    OUT.color = n6_Color;
    OUT.alpha = n7_Out;
}
