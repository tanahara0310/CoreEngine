// 動く光の照り返し（DDGI）の点を球で描く：球の向きの照り返しをアンリットで G バッファへ書く
#include "DDGIProbeDebug.hlsli"

Texture2D<float4> gDDGIIrradiance : register(t1);
SamplerState gDDGISampler : register(s0);

struct DDGIProbeDebugGBufferOutput
{
    float4 albedoAO : SV_TARGET0;         // rgb = アルベド、a = AO
    float4 normalRoughness : SV_TARGET1;  // rgb = ワールド法線（0〜1 に詰めた値）、a = 0（アンリット）
    float4 emissiveMetallic : SV_TARGET2; // rgb = アンリットの色、a = 金属度
    float4 motionVector : SV_TARGET3;     // rg = NDC の動き、b = 水面の印（0）、a = 動く物の印（0）
};

DDGIProbeDebugGBufferOutput main(DDGIProbeDebugVertexOutput input)
{
    const float3 normal = normalize(input.normal);
    float3 color;
    if (input.updateCount == kDDGIProbeStateBuried)
    {
        // 物に埋まって、外へずらしても出られない点
        color = float3(0.3f, 0.02f, 0.02f);
    }
    else if (input.updateCount == kDDGIProbeStateEmpty)
    {
        // まわりの格子の箱の中に面が無い点
        color = float3(0.06f, 0.06f, 0.06f);
    }
    else if (input.updateCount < 1.0f)
    {
        // まだ一度も測っていない点
        color = float3(0.25f, 0.0f, 0.25f);
    }
    else
    {
        const float3 encoded = gDDGIIrradiance.SampleLevel(gDDGISampler,
            DDGIAtlasUV(input.atlasCoord, normal, kDDGIIrradianceTexels, gDDGIVolume.irradianceTexelSize), 0.0f).rgb;
        color = pow(max(encoded, 0.0f), kDDGIIrradianceGamma) * gDDGIVolume.intensity;
        if (input.highlight > 0.0f)
        {
            // 大きく変わって速く混ぜている点（入れた直後の点と、新しく入った端の点も含む）
            color = float3(1.0f, 0.8f, 0.0f) * max(dot(color, float3(0.2126f, 0.7152f, 0.0722f)) * 2.0f, 0.25f);
        }
    }

    DDGIProbeDebugGBufferOutput output;
    output.albedoAO = float4(0.0f, 0.0f, 0.0f, 1.0f);
    output.normalRoughness = float4(normal * 0.5f + 0.5f, 0.0f);
    output.emissiveMetallic = float4(color, 0.0f);
    output.motionVector = float4(
        input.currentClip.xy / input.currentClip.w - input.previousClip.xy / input.previousClip.w, 0.0f, 0.0f);
    return output;
}
