// ============================================================
// デカール：箱の中に入っている面の材質（G バッファ）を書き換える
// 深度から面の位置と向きを求め、届くデカールを下から順に重ねて、最後に 1 回だけ書く。
// 1 枚も当たらなかった画素には書かない。
// デカールが届く升（16x16 画素）だけを、1 グループで 1 つずつ受け持つ。
// ============================================================

#include "../Include/Common/ColorSpace.hlsli"
#include "../Include/Common/SurfaceMarks.hlsli"
#include "../Include/Decal/DecalCommon.hlsli"

Texture2D<float> gSceneDepth : register(t0);
Texture2D<float4> gMotionVector : register(t1);
StructuredBuffer<DecalInstance> gDecals : register(t2);
StructuredBuffer<uint2> gDecalTiles : register(t3);     // x = 升の位置（下位 16 ビットが横）/ y = 印のある語
StructuredBuffer<uint> gDecalTileMasks : register(t4);  // 升ごとに kDecalMaskWords 語
StructuredBuffer<uint> gDecalArguments : register(t5);  // [kDecalTileCountIndex] = 升の数
RWTexture2D<float4> gAlbedoAO : register(u0); // rgb は sRGB の値のまま
RWTexture2D<float4> gNormalRoughness : register(u1);
RWTexture2D<float4> gEmissiveMetallic : register(u2);

SamplerState gDecalSampler : register(s0);

#include "../Include/Common/SurfaceGeometry.hlsli"

/// @brief 動く物の印（motionVector.a）がこれ以上なら貼らない
static const float kMovingObjectMark = 0.5f;
/// @brief 面をかすめる視線で、絵のにじみの幅を求める式の分母の下限
static const float kMinFacing = 0.01f;

/// @brief 升に届く枚数の色（青 1 枚 → 緑 8 枚 → 赤 16 枚以上）
float3 TileCountColor(uint count)
{
    const float level = saturate((float)count / 16.0f);
    return saturate(float3(level * 2.0f - 1.0f, 1.0f - abs(level * 2.0f - 1.0f), 1.0f - level * 2.0f));
}

/// @brief 升に届く枚数
uint CountTileDecals(uint slot, uint words)
{
    uint count = 0;
    while (words != 0)
    {
        count += countbits(gDecalTileMasks[slot * kDecalMaskWords + firstbitlow(words)]);
        words &= words - 1;
    }
    return count;
}

[numthreads(16, 16, 1)]
void main(uint3 groupId : SV_GroupID, uint3 groupThreadId : SV_GroupThreadID)
{
    const uint slot = groupId.y * kDecalTilesPerRow + groupId.x;
    if (slot >= gDecalArguments[kDecalTileCountIndex])
    {
        return;
    }
    const uint2 tile = gDecalTiles[slot];
    const uint2 pixel = uint2(tile.x & 0xffffu, tile.x >> 16) * kDecalTileSize + groupThreadId.xy;
    if (any(pixel >= uint2(gWidth, gHeight)))
    {
        return;
    }
    const float ndcDepth = gSceneDepth.Load(int3(pixel, 0));
    if (IsBackgroundDepth(ndcDepth))
    {
        return;
    }
    // 照らさない材質（粗さ 0）・透ける面（金属度が負）・動く物・受けない面には貼らない
    const float4 normalRoughness = gNormalRoughness[pixel];
    const float4 emissiveMetallic = gEmissiveMetallic[pixel];
    const float2 marks = gMotionVector.Load(int3(pixel, 0)).ba;
    if (normalRoughness.a == 0.0f || emissiveMetallic.a < 0.0f
        || marks.y >= kMovingObjectMark || HasSurfaceMark(marks.x, kSurfaceMarkRejectsDecals))
    {
        return;
    }
    const float4 albedoAO = gAlbedoAO[pixel];
    if (gDebugTiles != 0)
    {
        gAlbedoAO[pixel] = float4(lerp(albedoAO.rgb, TileCountColor(CountTileDecals(slot, tile.y)), 0.7f), albedoAO.a);
        return;
    }

    DecalSurface surface;
    surface.albedo = SRGBToLinear(albedoAO.rgb);
    surface.occlusion = albedoAO.a;
    surface.normal = normalize(normalRoughness.rgb * 2.0f - 1.0f);
    surface.roughness = normalRoughness.a;
    surface.emissive = emissiveMetallic.rgb;
    surface.metallic = emissiveMetallic.a;

    const float3 ray = PixelViewRay(pixel);
    const float viewDepth = LinearizeViewDepth(ndcDepth, gProjectionZW);
    DecalGeometry geometry;
    geometry.position = ray * viewDepth;
    geometry.faceNormal = LoadFaceNormal(int2(pixel), ndcDepth, geometry.position, viewDepth, surface.normal);
    const float facing = min(dot(ray, geometry.faceNormal), -kMinFacing);
    geometry.positionDdx = viewDepth * (gRayStepX - ray * (dot(gRayStepX, geometry.faceNormal) / facing));
    geometry.positionDdy = viewDepth * (gRayStepY - ray * (dot(gRayStepY, geometry.faceNormal) / facing));

    uint touched = 0;
    // 印は下に重なる物から順に並ぶ
    for (uint words = tile.y; words != 0; words &= words - 1)
    {
        const uint word = firstbitlow(words);
        for (uint bits = gDecalTileMasks[slot * kDecalMaskWords + word]; bits != 0; bits &= bits - 1)
        {
            ApplyDecal(gDecals[word * 32 + firstbitlow(bits)], geometry, gDecalSampler, surface, touched);
        }
    }

    if ((touched & kDecalTouchedAlbedoAO) != 0)
    {
        gAlbedoAO[pixel] = float4(LinearToSRGB(saturate(surface.albedo)), surface.occlusion);
    }
    if ((touched & kDecalTouchedNormalRoughness) != 0)
    {
        gNormalRoughness[pixel] = float4(surface.normal * 0.5f + 0.5f, surface.roughness);
    }
    if ((touched & kDecalTouchedEmissiveMetallic) != 0)
    {
        gEmissiveMetallic[pixel] = float4(surface.emissive, surface.metallic);
    }
}
