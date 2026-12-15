// Generated from Application/Assets/Materials/Vfx/Gallery/Gal_Tube.shadergraph. Changes are overwritten when the graph is saved.
// property narrow Float
// property turns Float
// property rise Float
// property spin Float
// property twist Float
// property cut Float
// property sway Float
// property soft Float
// property edge Float
#include "ParticleSurface.hlsli"
#include "ShaderGraphLibrary.hlsli"

struct GraphProperties
{
    float narrow;
    float turns;
    float rise;
    float spin;
    float twist;
    float cut;
    float sway;
    float soft;
    float edge;
};
ConstantBuffer<GraphProperties> gGraph : register(b10);

#include "GalleryVfx.hlsli"

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    // 15 Particle Color
    float4 n15_RGBA = IN.particleColor;
    float3 n15_RGB = IN.particleColor.rgb;
    float n15_A = IN.particleColor.a;
    // 11 UV
    float2 n11_Out = IN.uv;
    // 12 Time
    float n12_Time = IN.time;
    float n12_SineTime = sin(IN.time);
    float n12_CosineTime = cos(IN.time);
    float n12_DeltaTime = IN.deltaTime;
    float n12_UnscaledTime = IN.unscaledTime;
    // 13 Particle Custom
    float n13_Custom1 = IN.custom.x;
    float n13_Custom2 = IN.custom.y;
    // 2 Property
    float n2_Out = gGraph.narrow;
    // 3 Property
    float n3_Out = gGraph.turns;
    // 4 Property
    float n4_Out = gGraph.rise;
    // 5 Property
    float n5_Out = gGraph.spin;
    // 6 Property
    float n6_Out = gGraph.twist;
    // 7 Property
    float n7_Out = gGraph.cut;
    // 8 Property
    float n8_Out = gGraph.sway;
    // 9 Property
    float n9_Out = gGraph.soft;
    // 10 Property
    float n10_Out = gGraph.edge;
    // 14 Custom Function
    float n14_Shade = 0.0f;
    float n14_Density = 0.0f;
    TubeFlow_float(n11_Out, n12_Time, n13_Custom1, n2_Out, n3_Out, n4_Out, n5_Out, n6_Out, n7_Out, n8_Out, n9_Out, n10_Out, n14_Shade, n14_Density);
    // 16 Multiply
    float3 n16_Out = (n15_RGB * ((float3)(n14_Shade)));
    // 17 Multiply
    float n17_Out = (n14_Density * n15_A);

    OUT.color = n16_Out;
    OUT.alpha = n17_Out;
}
