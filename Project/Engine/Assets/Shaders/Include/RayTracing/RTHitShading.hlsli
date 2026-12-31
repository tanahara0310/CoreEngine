#ifndef RT_HIT_SHADING_HLSLI
#define RT_HIT_SHADING_HLSLI

// ============================================================
// レイが当たった三角形のヒットシェーディング
// ============================================================

#include "../Lighting/LightStructures.hlsli"
#include "../PBR/PBR.hlsli"
#include "../Common/ColorSpace.hlsli"
#include "../Common/NormalMap.hlsli"
// 濡れ暗色化・水面を通った日光の合成（DeferredLighting の水中ライティングと同じ式）
#include "../Lighting/ShadowLightFloor.hlsli"
#include "../Lighting/UnderwaterLighting.hlsli"
// 水が引いたあとの濡れ跡（DeferredLighting と同じ式）
#include "../Lighting/WetSurface.hlsli"
#include "../../Cloud/Common/CloudShadowCommon.hlsli"
// 雨の濡れ（RainSurface と同じ式）
#include "../Rain/RainMapCommon.hlsli"
#include "../Rain/RainMaterial.hlsli"
// 材質の表・頂点・テクスチャの引き方
#include "RTSceneTables.hlsli"
// 動く光の照り返し（DDGI）の読み方
#include "../Lighting/DDGISampling.hlsli"

// 表・テクスチャ・ライトは ResourceDescriptorHeap からヒープ内インデックスで引く
// （ルートシグネチャに CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED が要る）
cbuffer RTHitShadingConstants : register(b2, RT_HIT_REGISTER_SPACE)
{
    uint gHitInstanceTableIndex;   // RTHitInstance の表（TLAS のインスタンスと同じ並び）
    uint gHitSubMeshTableIndex;    // RTHitSubMesh の表
    uint gDirectionalLightsIndex;  // DirectionalLightData の配列（0 番がメインライト）
    uint gDirectionalLightCount;   // ディレクショナルライトの数
    uint gSkyIrradianceSHIndex;    // 空の放射照度の SH9（float4 × 9）
    uint gSkyAmbientEnabled;       // 1 = 空の光で照らす
    float gSkyAmbientScale;        // 空の輝度単位 → サーフェス光単位
    uint gHitShadingEnabled;       // 1 = 表がそろっている
    uint gSkySpecularMapIndex;     // 空のスペキュラキューブマップ（5 ミップ）
    uint gSkySpecularEnabled;      // 1 = 空の映り込みを足す
    uint gCloudShadowMapIndex;     // 雲の影のマップ（kRTHitNoTexture = 雲の影なし）
    float gCloudShadowStrength;    // 雲の影の強さ
    // 雲の影のマップが覆う範囲（CloudShadowConstants と同じ値）
    float2 gCloudShadowRegionCenterXZ;
    float gCloudShadowRegionSize;
    float gCloudShadowAnchorY;
    float gCloudShadowEdgeFadeStart;
    // 濡れ跡（DeferredLighting の gWetSurface と同じ値）
    uint gWetSurfaceEnabled;          // 1 = 濡れ跡を描く
    float gWetSurfaceBottomHeight;    // 表の下端（今の水面の高さ）[m]
    float gWetSurfaceSamplesPerMeter; // 1 m あたりの標本の数
    float4 gWetSurfaceRegion;         // xy = 水面の範囲の中心 / zw = 範囲の半分の幅
    float4 gWetSurfaceTable[kWetSurfaceTableVectorCount]; // 下端から上へ並べた濡れ具合（4 つずつ詰める）
    // 動く光の照り返し（DDGI）。gHitDDGIVolume.cascadeCount が 0 なら読まない
    uint gHitDDGIIrradianceIndex;     // 点の照り返し
    uint gHitDDGIDistanceIndex;       // 点から見た距離
    uint gHitDDGIProbeDataIndex;      // 点の状態
    // 雨の濡れ。gHitRainWetness が 0 なら濡らさない
    uint gHitRainMapIndex;            // 雨が当たる所の地図（kRTHitNoTexture = 地図なし）
    float2 gHitRainSlope;             // 1 m 上がるごとに、雨の筋が横へずれる量
    float2 gHitRainMapCenter;         // 地図の真ん中の XZ（高さ 0 の所）[m]
    float gHitRainMapHalfExtent;      // 地図の半分の広さ [m]
    float gHitRainWetness;            // 濡れ具合
    float gHitRainWetRoughness;       // 濡れきった面の粗さの上限
    float gHitRainWetAlbedoScale;     // いちばんしみ込む面が濡れきったときの色の倍率
    // 点光源・スポット・エリアの表と、まわり用のライトの格子。gHitLightGridLightCount が 0 なら照らさない
    uint gHitLocalLightsIndex;        // ライトの表
    uint gHitLightGridListIndex;      // 格子に入っているライトの、表の行の番号
    uint gHitLightGridCellsIndex;     // 格子の升ごとの、届くライトの印
    uint gHitLightGridLightCount;     // 格子に入っているライトの数
    float3 gHitLightGridCenter;       // 格子の中心
    uint gHitLightProfilesIndex;      // 配光の表
    DDGIVolume gHitDDGIVolume;        // 点の入れ物
};

float LoadWetSurfaceSample(uint n)
{
    return gWetSurfaceTable[n >> 2][n & 3u];
}

static const float kRTHitSkySpecularMipCount = 5.0f;

/// @brief 当たった点の面の情報
struct RTHitSurface
{
    float3 position;   // ワールド座標
    float3 normal;     // 補間した法線に法線マップを掛けたもの（レイが来た側を向く）
    float3 albedo;     // アンリットの材質では出す色そのもの
    float3 emissive;
    float metallic;
    float roughness;
    float ao;          // 環境光に掛ける AO（1 = 遮蔽なし）
    bool lit;          // false ならアンリット
    bool moving;       // 動く物（スキンメッシュ）。濡れ跡を付けない
    bool receivesRain; // 雨に濡れる
    bool thin;         // アルファで抜く材質（葉など、裏からも見える薄い物）
};

/// @brief この定数の材質の表（表がそろっていなければ表なし）
RTSceneTables GetHitShadingTables()
{
    if (gHitShadingEnabled == 0)
    {
        return NoRTSceneTables();
    }
    return MakeRTSceneTables(gHitInstanceTableIndex, gHitSubMeshTableIndex);
}

/// @brief 当たった三角形の頂点と材質から面の情報を組み立てる（表がそろっていること）
/// @param hit          当たった三角形
/// @param rayDirection レイの向き（正規化済み）
/// @param coneWidth    交点でのレイの広がりの幅（m。テクスチャのミップの選択に使う）
RTHitSurface FetchHitSurface(RTHitPrimitive hit, float3 rayDirection, float coneWidth)
{
    const RTHitTriangle tri = LoadRTHitTriangle(GetHitShadingTables(), hit, rayDirection);
    const RTHitSubMesh subMesh = tri.subMesh;
    ByteAddressBuffer vertexBuffer = ResourceDescriptorHeap[NonUniformResourceIndex(tri.instance.vertexBufferIndex)];

    float3 normals[3];
    float3 tangents[3];
    [unroll]
    for (uint v = 0; v < 3; ++v)
    {
        normals[v] = asfloat(vertexBuffer.Load3(tri.vertexOffsets[v] + kRTHitVertexNormalOffset));
        tangents[v] = asfloat(vertexBuffer.Load3(tri.vertexOffsets[v] + kRTHitVertexTangentOffset));
    }
    const float3 weights = tri.weights;

    RTHitSurface surface;
    surface.position = tri.positions[0] * weights.x + tri.positions[1] * weights.y + tri.positions[2] * weights.z;

    // 補間した法線を、レイが来た側を向く面の法線と同じ側へ向ける
    float3 normal = TransformHitNormal(
        tri.instance, normals[0] * weights.x + normals[1] * weights.y + normals[2] * weights.z);
    normal = (dot(normal, normal) > 1.0e-12f) ? normalize(normal) : tri.faceNormal;
    if (dot(normal, tri.faceNormal) < 0.0f)
    {
        normal = -normal;
    }
    surface.normal = normal;

    // レイが面に落とす幅（テクスチャのミップの選択に使う）
    const float footprintLog2 = RTHitFootprintLog2(tri, rayDirection, coneWidth);

    const float4 baseColor = SampleRTHitBaseColor(tri, footprintLog2);
    float3 emissive = subMesh.emissive;
    if (subMesh.emissiveTextureIndex != kRTHitNoTexture)
    {
        emissive *= SampleRTHitTexture(subMesh.emissiveTextureIndex, tri, footprintLog2).rgb;
    }

    // 法線マップ（GBuffer.PS と同じ。接線を法線に直交させ、従法線は三角形の UV から画像の上へ向ける）
    if (subMesh.normalTextureIndex != kRTHitNoTexture)
    {
        float3 tangent = TransformHitDirection(
            tri.instance, tangents[0] * weights.x + tangents[1] * weights.y + tangents[2] * weights.z);
        tangent -= dot(tangent, normal) * normal;
        if (dot(tangent, tangent) > 1.0e-12f)
        {
            tangent = normalize(tangent);
            const float bitangentSign = NormalMapBitangentSign(normal, tangent,
                tri.positions[1] - tri.positions[0], tri.positions[2] - tri.positions[0], tri.edgeUv1, tri.edgeUv2);
            const float3 tangentSpaceNormal =
                UnpackNormalMap(SampleRTHitTexture(subMesh.normalTextureIndex, tri, footprintLog2));
            const float3 mappedNormal = normalize(
                tangent * tangentSpaceNormal.x + cross(normal, tangent) * (bitangentSign * tangentSpaceNormal.y)
                + normal * tangentSpaceNormal.z);
            // 面の裏へ回り込んだ法線は使わない
            if (dot(mappedNormal, tri.faceNormal) > 0.0f)
            {
                surface.normal = mappedNormal;
            }
        }
    }

    // 金属性・粗さはファクター × テクスチャ（B = 金属性・G = 粗さ。GBuffer.PS と同じ）
    float metallic = subMesh.metallic;
    float roughness = subMesh.roughness;
    if (subMesh.metallicRoughnessTextureIndex != kRTHitNoTexture)
    {
        const float4 metallicRoughnessSample =
            SampleRTHitTexture(subMesh.metallicRoughnessTextureIndex, tri, footprintLog2);
        metallic *= metallicRoughnessSample.b;
        roughness *= metallicRoughnessSample.g;
    }

    // AO（GBuffer.PS と同じく強さで 1 と混ぜる）
    surface.ao = 1.0f;
    if (subMesh.occlusionTextureIndex != kRTHitNoTexture)
    {
        const float occlusion = SampleRTHitTexture(subMesh.occlusionTextureIndex, tri, footprintLog2).r;
        surface.ao = saturate(lerp(1.0f, occlusion, subMesh.occlusionStrength));
    }

    surface.albedo = saturate(baseColor.rgb);
    surface.emissive = emissive;
    surface.metallic = saturate(metallic);
    surface.roughness = saturate(max(roughness, 0.01f));
    surface.lit = (subMesh.flags & kRTHitSubMeshFlagLit) != 0;
    surface.moving = (subMesh.flags & kRTHitSubMeshFlagMoving) != 0;
    surface.receivesRain = (subMesh.flags & kRTHitSubMeshFlagRejectRain) == 0;
    surface.thin = (subMesh.flags & kRTHitSubMeshFlagThin) != 0;
    return surface;
}

/// @brief 光源からの光に掛ける雲の影を返す（DeferredLighting と同じ。1 = 雲の影なし）
/// @param position 照らす点
/// @param toLight  光源の方向（正規化済み）
float SampleHitCloudShadow(float3 position, float3 toLight)
{
    if (gCloudShadowMapIndex == kRTHitNoTexture || gCloudShadowStrength <= 0.0f)
    {
        return 1.0f;
    }
    Texture2D<float> cloudShadowMap = ResourceDescriptorHeap[gCloudShadowMapIndex];
    CloudShadowConstants cloudShadow;
    cloudShadow.regionCenterX = gCloudShadowRegionCenterXZ.x;
    cloudShadow.regionCenterZ = gCloudShadowRegionCenterXZ.y;
    cloudShadow.regionSizeM = gCloudShadowRegionSize;
    cloudShadow.anchorWorldY = gCloudShadowAnchorY;
    cloudShadow.edgeFadeStart = gCloudShadowEdgeFadeStart;
    cloudShadow.sceneStrength = gCloudShadowStrength;
    cloudShadow.rowOffset = 0u;
    cloudShadow.pad1 = 0.0f;
    return lerp(1.0f, SampleCloudShadow(cloudShadowMap, gLinearWrap, position, toLight, cloudShadow), gCloudShadowStrength);
}

/// @brief 水中の点を照らすときの値（DeferredLighting の水中ライティングと同じ扱い）
struct RTHitUnderwaterLighting
{
    float factor;                 // 0 = 水上 / 1 = 水中（メインライトの直接光を透過光へ置き換える割合）
    float3 ambientTransmittance;  // 空の光と補助ライトに掛ける水の透過率
    float3 transmittedMainLight;  // 水面を通って届くメインライトの放射照度（factor を掛けた値）
};

/// @brief 水上の点の値（水中ライティングを使わない）
RTHitUnderwaterLighting AboveWaterLighting()
{
    RTHitUnderwaterLighting lighting;
    lighting.factor = 0.0f;
    lighting.ambientTransmittance = float3(1.0f, 1.0f, 1.0f);
    lighting.transmittedMainLight = float3(0.0f, 0.0f, 0.0f);
    return lighting;
}

/// @brief 当たった面の、雨の濡れ具合 [0,1]
float SampleHitRainWetness(RTHitSurface surface)
{
    if (gHitRainWetness <= 0.0f || !surface.receivesRain)
    {
        return 0.0f;
    }
    // 動く物は、面の向きを真上と見なす
    const float3 normal = surface.moving ? float3(0.0f, 1.0f, 0.0f) : surface.normal;
    const float wetness = gHitRainWetness * RainCatch(normal.y, normal.y);
    const float3 position = surface.position + float3(normal.x, 0.0f, normal.z) * kRainWallOffset;
    const float2 column = position.xz - gHitRainSlope * position.y;
    if (gHitRainMapIndex == kRTHitNoTexture || any(abs(column - gHitRainMapCenter) >= gHitRainMapHalfExtent))
    {
        return wetness;
    }
    Texture2D<float> rainMap = ResourceDescriptorHeap[gHitRainMapIndex];
    const int2 texel = (int2)floor(column * kRainMapTexelsPerMeter) & (int)(kRainMapResolution - 1);
    return wetness * saturate(2.0f - (rainMap.Load(int3(texel, 0)) - position.y) / RainHeightBias(normal));
}

/// @brief 当たった面の色と粗さを、濡れた面の値にする（照らす前に 1 回掛ける）
/// @param underwaterFactor 水中の割合（0 = 水上 / 1 = 水中。水中の面の粗さは変えない）
RTHitSurface WetHitSurface(RTHitSurface surface, float underwaterFactor)
{
    if (!surface.lit)
    {
        return surface;
    }
    // 濡れ跡（水が引いたあとの濡れた面）。動く物には付けない
    float wetness = 0.0f;
    if (gWetSurfaceEnabled != 0 && !surface.moving)
    {
        wetness = SampleWetSurface(
            surface.position, gWetSurfaceBottomHeight, gWetSurfaceSamplesPerMeter,
            gWetSurfaceRegion.xy, gWetSurfaceRegion.zw);
    }
    const float rainWetness = SampleHitRainWetness(surface) * (1.0f - underwaterFactor);
    // 水辺の濡れ跡と雨の濡れは、濃い方だけを使う。金属の色は反射の色なので変えない
    const float3 albedo = min(ApplyWetDarkening(surface.albedo, max(underwaterFactor, wetness)),
        surface.albedo * WetAlbedoFactor(surface.roughness, surface.metallic, rainWetness, gHitRainWetAlbedoScale));
    surface.albedo = lerp(albedo, surface.albedo, surface.metallic);
    surface.roughness = min(ApplyWetRoughness(surface.roughness, wetness * (1.0f - underwaterFactor)),
        WetRoughness(surface.roughness, rainWetness, gHitRainWetRoughness));
    return surface;
}

/// @brief 当たった面の環境光の選び方
struct RTHitAmbient
{
    float3 diffuse;         // 面に届く拡散の環境光（放射照度 / π・サーフェス光単位）
    float diffuseShare;     // 空の光（空が無ければ半球ランバート）を diffuse に置き換える割合
    bool skySpecular;       // 空の映り込みを足す
    float skySpecularScale; // 空の映り込みに掛ける割合
};

/// @brief 空の光で照らす環境光（DDGI を読まない）
RTHitAmbient SkyRTHitAmbient()
{
    RTHitAmbient ambient;
    ambient.diffuse = float3(0.0f, 0.0f, 0.0f);
    ambient.diffuseShare = 0.0f;
    ambient.skySpecular = true;
    ambient.skySpecularScale = 1.0f;
    return ambient;
}

/// @brief DDGI の点から読んだ値を、空の光と混ぜた環境光
/// @param ddgi      DDGISampleIrradiance の値
/// @param intensity 照り返しの強さ
RTHitAmbient BlendRTHitAmbient(float3 normal, float4 ddgi, float intensity)
{
    RTHitAmbient ambient = SkyRTHitAmbient();
    if (ddgi.a <= 0.0f)
    {
        return ambient;
    }
    if (gSkyAmbientEnabled == 0)
    {
        ambient.diffuse = ddgi.rgb * intensity;
        ambient.diffuseShare = ddgi.a;
        return ambient;
    }
    StructuredBuffer<float4> skyIrradianceSH = ResourceDescriptorHeap[gSkyIrradianceSHIndex];
    const float3 skyIrradiance = EvaluateSkyIrradianceSH9(skyIrradianceSH, normal) * gSkyAmbientScale;
    ambient.diffuse = DDGIBlendSkyIrradiance(skyIrradiance, ddgi, intensity);
    ambient.diffuseShare = 1.0f;
    ambient.skySpecularScale = DDGISkySpecularOcclusion(ambient.diffuse, skyIrradiance);
    return ambient;
}

/// @brief 当たった面の環境光（DeferredLighting と同じ。DDGI の点があれば空の光の拡散を点の値と混ぜ、
///        空の映り込みを拡散が暗くなった割合で暗くする）
/// @param toViewer 面から見る側への向き
RTHitAmbient SceneRTHitAmbient(RTHitSurface surface, float3 toViewer)
{
    if (gHitDDGIVolume.cascadeCount == 0 || !surface.lit)
    {
        return SkyRTHitAmbient();
    }
    Texture2D<float4> irradiance = ResourceDescriptorHeap[gHitDDGIIrradianceIndex];
    Texture2D<float2> distance = ResourceDescriptorHeap[gHitDDGIDistanceIndex];
    Texture2D<float4> probeData = ResourceDescriptorHeap[gHitDDGIProbeDataIndex];
    const float4 ddgi = DDGISampleIrradiance(gHitDDGIVolume, irradiance, distance, probeData, gLinearWrap,
        surface.position, surface.normal, toViewer);
    return BlendRTHitAmbient(surface.normal, ddgi, gHitDDGIVolume.intensity);
}

/// @brief 当たった面の放射輝度を、環境光を選んで返す（DeferredLighting と同じ式。影はメインライトだけ。
///        点光源・スポット・エリアの光は RTHitLocalLights.hlsli が足す）
/// @param surface             濡れた面の値にした面（WetHitSurface）
/// @param toViewer            面から見る側への向き（レイの向きの逆）
/// @param mainLightVisibility メインライトの日向率（1 = 日向 / 0 = 影）
/// @param underwater          水中の点を照らす値（水上の点は AboveWaterLighting()）
/// @param ambient             環境光の選び方
float3 ShadeHitSurfaceWithAmbient(
    RTHitSurface surface, float3 toViewer, float mainLightVisibility, RTHitUnderwaterLighting underwater,
    RTHitAmbient ambient)
{
    if (!surface.lit)
    {
        return surface.albedo;
    }

    const float roughness = surface.roughness;
    const float3 albedo = surface.albedo;
    const float3 F0 = lerp(float3(DIELECTRIC_F0, DIELECTRIC_F0, DIELECTRIC_F0), albedo, surface.metallic);
    float3 color = surface.emissive;
    float mainLightCloudShadow = 1.0f;
    if (gDirectionalLightCount > 0)
    {
        StructuredBuffer<DirectionalLightData> lights = ResourceDescriptorHeap[gDirectionalLightsIndex];
        for (uint i = 0; i < gDirectionalLightCount; ++i)
        {
            const DirectionalLightData light = lights[i];
            if (!light.enabled)
            {
                continue;
            }
            const float3 L = normalize(-light.direction);
            const float shadow = (i == 0) ? mainLightVisibility : 1.0f;
            const float cloudShadow = SampleHitCloudShadow(surface.position, L);
            // メインライトの直接光は水中の割合だけ消し、補助ライトは水の透過率で弱める
            const float3 lightScale = (i == 0)
                ? float3(1.0f, 1.0f, 1.0f) * (1.0f - underwater.factor)
                : underwater.ambientTransmittance;
            color += CalculatePBRLighting(
                surface.normal, toViewer, L, light.color.rgb, light.intensity,
                albedo, surface.metallic, roughness, 1.0f) * shadow * cloudShadow * lightScale;
            if (gSkyAmbientEnabled == 0)
            {
                color += CalculateHalfLambertAmbient(
                    surface.normal, L, light.color.rgb, light.intensity, albedo, surface.metallic, surface.ao)
                    * ApplyShadowLightFloor(shadow) * underwater.ambientTransmittance * (1.0f - ambient.diffuseShare);
            }
            if (i == 0)
            {
                mainLightCloudShadow = cloudShadow;
            }
        }
    }

    // 消したメインライトの代わりに、水面を通って届くメインライトで照らす
    if (underwater.factor > 0.0f)
    {
        color += CompositeUnderwaterCaustics(
            underwater.transmittedMainLight, albedo, F0, surface.metallic, mainLightVisibility)
            * mainLightCloudShadow;
    }

    // 環境光の拡散（渡された値と、太陽の影を掛けない空の光。さえぎりは AO が受け持つ）
    float3 ambientDiffuse = ambient.diffuse * ambient.diffuseShare;
    if (gSkyAmbientEnabled != 0 && ambient.diffuseShare < 1.0f)
    {
        StructuredBuffer<float4> skyIrradianceSH = ResourceDescriptorHeap[gSkyIrradianceSHIndex];
        ambientDiffuse += EvaluateSkyIrradianceSH9(skyIrradianceSH, surface.normal) * gSkyAmbientScale
            * (1.0f - ambient.diffuseShare);
    }
    color += albedo * (1.0f - surface.metallic) * ambientDiffuse * surface.ao * underwater.ambientTransmittance;

    if (gSkyAmbientEnabled != 0)
    {
        if (gSkySpecularEnabled != 0 && ambient.skySpecular)
        {
            TextureCube<float4> skySpecularMap = ResourceDescriptorHeap[gSkySpecularMapIndex];
            const float NdotV = saturate(dot(surface.normal, toViewer));
            const float3 R = reflect(-toViewer, surface.normal);
            const float3 prefiltered = skySpecularMap.SampleLevel(
                gLinearWrap, R, roughness * (kRTHitSkySpecularMipCount - 1.0f)).rgb;
            const float2 envBRDF = EnvBRDFApprox(roughness, NdotV);
            color += prefiltered * (F0 * envBRDF.x + envBRDF.y) * gSkyAmbientScale * ambient.skySpecularScale
                * surface.ao * underwater.ambientTransmittance;
        }
    }
    return color;
}

/// @brief 当たった面の放射輝度を返す（DeferredLighting と同じ式。影はメインライトだけ。
///        環境光は空の光と DDGI の点の値。点光源・スポット・エリアの光は RTHitLocalLights.hlsli が足す）
/// @param surface             濡れた面の値にした面（WetHitSurface）
/// @param toViewer            面から見る側への向き（レイの向きの逆）
/// @param mainLightVisibility メインライトの日向率（1 = 日向 / 0 = 影）
/// @param underwater          水中の点を照らす値（水上の点は AboveWaterLighting()）
float3 ShadeHitSurface(
    RTHitSurface surface, float3 toViewer, float mainLightVisibility, RTHitUnderwaterLighting underwater)
{
    return ShadeHitSurfaceWithAmbient(
        surface, toViewer, mainLightVisibility, underwater, SceneRTHitAmbient(surface, toViewer));
}

#endif // RT_HIT_SHADING_HLSLI
