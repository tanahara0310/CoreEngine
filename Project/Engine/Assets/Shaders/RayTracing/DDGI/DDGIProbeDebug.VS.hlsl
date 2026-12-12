// 動く光の照り返し（DDGI）の点を球で描く：頂点の番号から球の頂点を作る
#include "DDGIProbeDebug.hlsli"

Texture2D<float4> gDDGIProbeData : register(t0);

DDGIProbeDebugVertexOutput main(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    // 四角形 1 つを三角形 2 つで描く
    static const uint2 kQuadCorners[6] = {
        uint2(0, 0), uint2(1, 0), uint2(0, 1),
        uint2(1, 0), uint2(1, 1), uint2(0, 1),
    };
    const uint quad = vertexId / 6;
    const uint2 corner = kQuadCorners[vertexId % 6];
    const uint slice = quad % kDDGIProbeSphereSlices + corner.x;
    const uint stack = quad / kDDGIProbeSphereSlices + corner.y;
    const float theta = 3.14159265f * float(stack) / float(kDDGIProbeSphereStacks);
    const float phi = 6.28318531f * float(slice) / float(kDDGIProbeSphereSlices);
    const float3 normal = float3(sin(theta) * cos(phi), cos(theta), sin(theta) * sin(phi));

    uint cascade;
    uint3 storage;
    DDGIProbeFromIndex(gDDGIVolume, gFirstProbe + instanceId, cascade, storage);
    const uint2 atlasCoord = DDGIProbeAtlasCoord(gDDGIVolume, cascade, storage);
    const float4 data = gDDGIProbeData.Load(int3(atlasCoord, 0));
    const int3 grid = DDGIGridFromStorage(gDDGIVolume, cascade, storage);
    const float spacing = gDDGIVolume.cascadeOriginSpacing[cascade].w;
    // まわりに面が無い点は小さく描く
    const float radius = gProbeRadius * spacing * ((data.w == kDDGIProbeStateEmpty) ? 0.4f : 1.0f);
    const float3 worldPosition = DDGIGridPosition(gDDGIVolume, cascade, grid) + data.xyz + normal * radius;

    DDGIProbeDebugVertexOutput output;
    output.currentClip = mul(float4(worldPosition, 1.0f), gViewProjection);
    output.previousClip = mul(float4(worldPosition, 1.0f), gPrevViewProjection);
    output.position = output.currentClip;
    output.normal = normal;
    output.atlasCoord = atlasCoord;
    output.updateCount = data.w;
    output.highlight = (data.w >= 1.0f && data.w < gHighlightCount) ? 1.0f : 0.0f;
    return output;
}
