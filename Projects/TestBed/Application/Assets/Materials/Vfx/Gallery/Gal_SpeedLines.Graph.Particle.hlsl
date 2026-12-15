// Generated from Application/Assets/Materials/Vfx/Gallery/Gal_SpeedLines.shadergraph. Changes are overwritten when the graph is saved.
#include "ParticleSurface.hlsli"
#include "ShaderGraphLibrary.hlsli"

#include "GalleryVfx.hlsli"

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    // 5 Particle Color
    float4 n5_RGBA = IN.particleColor;
    float3 n5_RGB = IN.particleColor.rgb;
    float n5_A = IN.particleColor.a;
    // 2 UV
    float2 n2_Out = IN.uv;
    // 3 Time
    float n3_Time = IN.time;
    float n3_SineTime = sin(IN.time);
    float n3_CosineTime = cos(IN.time);
    float n3_DeltaTime = IN.deltaTime;
    float n3_UnscaledTime = IN.unscaledTime;
    // 4 Custom Function
    float n4_Alpha = 0.0f;
    SpeedLines_float(n2_Out, n3_Time, 0.42f, n4_Alpha);
    // 6 Multiply
    float n6_Out = (n4_Alpha * n5_A);

    OUT.color = n5_RGB;
    OUT.alpha = n6_Out;
}
