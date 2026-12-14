// Generated from Application/Assets/Materials/Vfx_ParticleDissolve.shadergraph. Changes are overwritten when the graph is saved.
// property edgeColor Color hdr
// property edgeWidth Float range 0.0f 0.3f
// property noiseScale Float
#include "ParticleSurface.hlsli"
#include "ShaderGraphLibrary.hlsli"

struct GraphProperties
{
    float4 edgeColor;
    float edgeWidth;
    float noiseScale;
};
ConstantBuffer<GraphProperties> gGraph : register(b10);

void Surface(ParticleInput IN, inout ParticleOutput OUT)
{
    // 12 Flipbook
    float2 n12_UV = IN.flipbookUV;
    float2 n12_NextUV = IN.flipbookNextUV;
    float n12_Blend = IN.flipbookBlend;
    // 13 Sample Texture 2D
    float4 n13_RGBA = gTexture.Sample(gSampler, n12_UV);
    float n13_R = n13_RGBA.r;
    float n13_G = n13_RGBA.g;
    float n13_B = n13_RGBA.b;
    float n13_A = n13_RGBA.a;
    // 14 Particle Color
    float4 n14_RGBA = IN.particleColor;
    float3 n14_RGB = IN.particleColor.rgb;
    float n14_A = IN.particleColor.a;
    // 15 Multiply
    float4 n15_Out = (n13_RGBA * n14_RGBA);
    // 10 Property
    float4 n10_Out = gGraph.edgeColor;
    // 4 Particle Custom
    float n4_Custom1 = IN.custom.x;
    float n4_Custom2 = IN.custom.y;
    // 2 Property
    float n2_Out = gGraph.noiseScale;
    // 3 Simple Noise
    float n3_Out = SG_SimpleNoise(IN.uv, n2_Out);
    // 5 Step
    float n5_Out = step(n4_Custom1, n3_Out);
    // 6 Property
    float n6_Out = gGraph.edgeWidth;
    // 7 Add
    float n7_Out = (n4_Custom1 + n6_Out);
    // 8 Step
    float n8_Out = step(n7_Out, n3_Out);
    // 9 Subtract
    float n9_Out = (n5_Out - n8_Out);
    // 11 Multiply
    float4 n11_Out = (n10_Out * ((float4)(n9_Out)));
    // 16 Add
    float4 n16_Out = (n15_Out + n11_Out);
    // 17 Split
    float n17_R = (n15_Out).x;
    float n17_G = (n15_Out).y;
    float n17_B = (n15_Out).z;
    float n17_A = (n15_Out).w;
    // 18 Multiply
    float n18_Out = (n17_A * n5_Out);

    OUT.color = (n16_Out).xyz;
    OUT.alpha = n18_Out;
}
