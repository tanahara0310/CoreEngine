// Generated from Application/Assets/Materials/Vfx/Gallery/Gal_HexShield.shadergraph. Changes are overwritten when the graph is saved.
#include "ParticleSurface.hlsli"
#include "ShaderGraphLibrary.hlsli"

#include "GalleryVfx.hlsli"

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    // 7 Particle Color
    float4 n7_RGBA = IN.particleColor;
    float3 n7_RGB = IN.particleColor.rgb;
    float n7_A = IN.particleColor.a;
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
    float n5_Light = 0.0f;
    float n5_Film = 0.0f;
    HexShield_float(n2_Out, n3_Time, n4_Custom1, n4_Custom2, n5_Light, n5_Film);
    // 6 Add
    float n6_Out = (n5_Light + n5_Film);
    // 8 Multiply
    float3 n8_Out = (n7_RGB * ((float3)(n6_Out)));

    OUT.color = n8_Out;
    OUT.alpha = n7_A;
}
