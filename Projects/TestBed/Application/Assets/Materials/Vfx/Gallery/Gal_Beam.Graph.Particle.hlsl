// Generated from Application/Assets/Materials/Vfx/Gallery/Gal_Beam.shadergraph. Changes are overwritten when the graph is saved.
#include "ParticleSurface.hlsli"
#include "ShaderGraphLibrary.hlsli"

#include "GalleryVfx.hlsli"

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    // 6 Particle Color
    float4 n6_RGBA = IN.particleColor;
    float3 n6_RGB = IN.particleColor.rgb;
    float n6_A = IN.particleColor.a;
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
    // 5 Custom Function
    float n5_Outer = 0.0f;
    float n5_Core = 0.0f;
    BeamCore_float(n2_Out, n3_Time, n4_Custom1, n4_Custom2, n5_Outer, n5_Core);
    // 7 Multiply
    float3 n7_Out = (n6_RGB * ((float3)(n5_Outer)));
    // 8 Multiply
    float n8_Out = (n5_Core * 1.0f);
    // 9 Add
    float3 n9_Out = (n7_Out + ((float3)(n8_Out)));

    OUT.color = n9_Out;
    OUT.alpha = n6_A;
}
