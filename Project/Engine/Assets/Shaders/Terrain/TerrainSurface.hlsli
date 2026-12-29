// ============================================================
// 地形の地表（材質の表・制御の図・色の図）を読む（Terrain.PS）
// ============================================================
#ifndef TERRAIN_SURFACE_INCLUDED
#define TERRAIN_SURFACE_INCLUDED

#include "TerrainCommon.hlsli"
#include "../Include/Common/NormalMap.hlsli"
#pragma dxc diagnostic push
#pragma dxc diagnostic ignored "-Wconversion"
#include "../Include/ThirdParty/hextiling.h"
#pragma dxc diagnostic pop

/// @brief 画像が無い印
static const uint kTerrainNoTexture = 0xFFFFFFFFu;

/// @brief gSurfaceFlags の印
static const uint kTerrainSurfacePhoto = 1u << 0;        // 近くを写真の画像で塗る
static const uint kTerrainSurfaceHexTiling = 1u << 1;    // 六角タイルで繰り返しを崩す
static const uint kTerrainSurfaceMacro = 1u << 2;        // 大きい 2 つの大きさで明暗をゆらす
static const uint kTerrainSurfaceCliff = 1u << 3;        // 急な斜面を横から当てる
static const uint kTerrainSurfaceHeightBlend = 1u << 4;  // 材質の境目を高さで混ぜる

/// @brief 大きい 2 つの大きさ（画像 1 枚の何倍か）
static const float kTerrainMacroScaleA = 6.1f;
static const float kTerrainMacroScaleB = 29.3f;

/// @brief 大きい大きさで読むミップ（いちばん小さいミップから数えた段。5 で一辺 16 画素）
static const int kTerrainMacroMipsFromLast = 5;

/// @brief 大きい大きさのむらを強める倍率（明るさの比を何乗するか）
static const float kTerrainMacroContrast = 1.5f;

/// @brief 高さで混ぜるときに、低い方を残す高さの差
static const float kTerrainHeightBlendDepth = 0.15f;

/// @brief 横から当て始める傾きと、横だけにする傾き（cos）
static const float kTerrainCliffStartCos = 0.7193398f;  // 44°
static const float kTerrainCliffFullCos = 0.6018150f;   // 53°

/// @brief 材質 1 つ分（TerrainMaterialGpu と同じ並び）
struct TerrainMaterialGpu
{
    uint albedo;            // 色の画像（ヒープの番号）
    uint normal;            // 法線の画像（DirectX の向き・BC5）
    uint roughness;         // 粗さの画像
    uint occlusion;         // AO の画像
    uint height;            // 高さの画像
    float inverseTileSize;  // 1 / 画像 1 枚が覆う長さ [1/m]
    float normalStrength;   // 法線の強さ
    float roughnessValue;   // 粗さ（画像が無いとき）
    float3 tint;            // 色（リニア）
    float heightBlend;      // 境目を高さで混ぜる幅
};

cbuffer gTerrainSurface : register(b1)
{
    uint gMaterialCount;         // 材質の枠の数（0 なら傾きで塗る仮の色）
    uint gSurfaceFlags;          // 読み方の印（kTerrainSurface*）
    float gSurfaceNearDistance;  // これより近くは写真の画像で塗る [m]
    float gSurfaceFadeWidth;     // 写真から色の図へ移る幅 [m]
    float gSurfaceGradientScale; // 画像の上での 1 画素分の動きに掛ける値（小さいほど細かい画像を読む）
    float3 gSurfacePadding;
};

Texture2D<uint> gControlMap : register(t1);    // 下の材質（bit 0〜4）・上の材質（5〜9）・上の割合（10〜17）
Texture2D<float4> gColorMap : register(t2);    // rgb = 遠くの色、a = 凹みで暗くする割合の残り
StructuredBuffer<TerrainMaterialGpu> gMaterials : register(t3);
SamplerState gSurfaceSampler : register(s0);   // 繰り返し・異方性
SamplerState gColorMapSampler : register(s1);  // 端で止める・線形

/// @brief 位置の 2 つの材質と、上の材質の割合
struct TerrainSurfaceMix
{
    uint lower;         // 重みの大きい材質
    uint upper;         // 次に重みの大きい材質
    float upperWeight;  // 上の材質の割合（0〜0.5）
};

/// @brief 地表の 1 つの材質を読んだ値
struct TerrainSurfaceSample
{
    float3 albedo;     // リニア
    float3 normal;     // 世界の向き
    float roughness;
    float occlusion;
    float height;      // 0〜1
};

/// @brief 1 つの面に当てた画像から読んだ値（法線は面の接空間）
struct TerrainPlaneSample
{
    float3 albedo;
    float3 tangentNormal;
    float roughness;
    float occlusion;
    float height;
};

/// @brief 画像を当てる面（uv と、その画面の微分）
struct TerrainPlane
{
    float2 uv;
    float2 duvdx;
    float2 duvdy;
};

/// @brief 世界の位置 XZ を囲む 4 つのサンプルの制御の値から、重みの大きい 2 つの材質を選ぶ
TerrainSurfaceMix SampleTerrainSurfaceMix(float2 xz)
{
    const float last = gSampleCount - 1.0f;
    const float2 grid = clamp((xz - gTerrainOriginXZ) / gSampleSpacing, 0.0f, last);
    const float2 cell = min(floor(grid), last - 1.0f);
    const float2 f = grid - cell;
    const int2 p = int2(cell);
    const float cornerWeights[4] = { (1.0f - f.x) * (1.0f - f.y), f.x * (1.0f - f.y), (1.0f - f.x) * f.y, f.x * f.y };
    const int2 offsets[4] = { int2(0, 0), int2(1, 0), int2(0, 1), int2(1, 1) };

    uint ids[8];
    float weights[8];
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        const uint control = gControlMap.Load(int3(p + offsets[i], 0));
        const float upper = float((control >> 10) & 255u) / 255.0f;
        ids[i * 2] = control & 31u;
        ids[i * 2 + 1] = (control >> 5) & 31u;
        weights[i * 2] = cornerWeights[i] * (1.0f - upper);
        weights[i * 2 + 1] = cornerWeights[i] * upper;
    }

    // 同じ材質の重みを合わせ、大きい順に 2 つ選ぶ
    float totals[8];
    [unroll]
    for (uint a = 0; a < 8; ++a)
    {
        float sum = 0.0f;
        [unroll]
        for (uint b = 0; b < 8; ++b)
        {
            sum += ids[b] == ids[a] ? weights[b] : 0.0f;
        }
        totals[a] = sum;
    }
    uint bestId = ids[0];
    float bestWeight = totals[0];
    [unroll]
    for (uint c = 1; c < 8; ++c)
    {
        if (totals[c] > bestWeight)
        {
            bestWeight = totals[c];
            bestId = ids[c];
        }
    }
    uint secondId = bestId;
    float secondWeight = 0.0f;
    [unroll]
    for (uint d = 0; d < 8; ++d)
    {
        if (ids[d] != bestId && totals[d] > secondWeight)
        {
            secondWeight = totals[d];
            secondId = ids[d];
        }
    }

    const uint lastMaterial = max(gMaterialCount, 1u) - 1u;
    TerrainSurfaceMix mix;
    mix.lower = min(bestId, lastMaterial);
    mix.upper = min(secondId, lastMaterial);
    mix.upperWeight = secondWeight / max(bestWeight + secondWeight, 1e-5f);
    return mix;
}

/// @brief 世界の位置 XZ の色の図（rgb = 遠くの色、a = 凹みで暗くする割合の残り）
float4 SampleTerrainColorMap(float2 xz)
{
    const float2 uv = ((xz - gTerrainOriginXZ) / gSampleSpacing + 0.5f) / gSampleCount;
    return gColorMap.SampleLevel(gColorMapSampler, uv, 0.0f);
}

/// @brief 番号の画像を読む
float4 SampleTerrainTexture(uint index, float2 uv, float2 duvdx, float2 duvdy)
{
    const Texture2D<float4> texture = ResourceDescriptorHeap[NonUniformResourceIndex(index)];
    return texture.SampleGrad(
        gSurfaceSampler, uv, duvdx * gSurfaceGradientScale, duvdy * gSurfaceGradientScale);
}

/// @brief 材質の画像を 1 か所で読む
TerrainPlaneSample SampleTerrainPlaneOnce(TerrainMaterialGpu material, float2 uv, float2 duvdx, float2 duvdy)
{
    TerrainPlaneSample result;
    result.albedo = 1.0f;
    result.tangentNormal = float3(0.0f, 0.0f, 1.0f);
    result.roughness = material.roughnessValue;
    result.occlusion = 1.0f;
    result.height = 0.5f;
    if (material.albedo != kTerrainNoTexture)
    {
        result.albedo = SampleTerrainTexture(material.albedo, uv, duvdx, duvdy).rgb;
    }
    if (material.normal != kTerrainNoTexture)
    {
        result.tangentNormal = UnpackNormalMap(SampleTerrainTexture(material.normal, uv, duvdx, duvdy));
    }
    if (material.roughness != kTerrainNoTexture)
    {
        result.roughness = SampleTerrainTexture(material.roughness, uv, duvdx, duvdy).r;
    }
    if (material.occlusion != kTerrainNoTexture)
    {
        result.occlusion = SampleTerrainTexture(material.occlusion, uv, duvdx, duvdy).r;
    }
    if (material.height != kTerrainNoTexture)
    {
        result.height = SampleTerrainTexture(material.height, uv, duvdx, duvdy).r;
    }
    return result;
}

/// @brief 材質の画像を六角タイルで読む。六角ごとに回してずらした 3 か所を、明るい方を先に出して混ぜる
TerrainPlaneSample SampleTerrainPlaneHex(TerrainMaterialGpu material, TerrainPlane plane)
{
    float w1, w2, w3;
    int2 vertex1, vertex2, vertex3;
    TriangleGrid(w1, w2, w3, vertex1, vertex2, vertex3, plane.uv);
    const int2 vertices[3] = { vertex1, vertex2, vertex3 };

    TerrainPlaneSample samples[3];
    float3 luminance;
    [unroll]
    for (uint i = 0; i < 3; ++i)
    {
        const float2x2 rotation = LoadRot2x2(vertices[i], 1.0f);
        const float2 center = MakeCenST(vertices[i]);
        const float2 uv = mul(plane.uv - center, rotation) + center + hash(float2(vertices[i]));
        samples[i] = SampleTerrainPlaneOnce(material, uv, mul(plane.duvdx, rotation), mul(plane.duvdy, rotation));
        samples[i].tangentNormal.xy = mul(rotation, samples[i].tangentNormal.xy);
        luminance[i] = dot(samples[i].albedo, float3(0.299f, 0.587f, 0.114f));
    }

    const float3 contrast = lerp(1.0f, luminance, g_fallOffContrast);
    float3 weights = contrast * pow(float3(w1, w2, w3), g_exp);
    weights /= weights.x + weights.y + weights.z;

    TerrainPlaneSample result;
    result.albedo = samples[0].albedo * weights.x + samples[1].albedo * weights.y + samples[2].albedo * weights.z;
    result.tangentNormal = samples[0].tangentNormal * weights.x + samples[1].tangentNormal * weights.y + samples[2].tangentNormal * weights.z;
    result.roughness = dot(float3(samples[0].roughness, samples[1].roughness, samples[2].roughness), weights);
    result.occlusion = dot(float3(samples[0].occlusion, samples[1].occlusion, samples[2].occlusion), weights);
    result.height = dot(float3(samples[0].height, samples[1].height, samples[2].height), weights);
    return result;
}

/// @brief 大きい 2 つの大きさで読んだ明るさと、画像の平均の明るさの比（明暗のゆらぎ）
/// @details 大きい大きさは一辺 16 画素ほどの粗いミップで読み、写真の大まかなむらだけを広げる
float SampleTerrainMacroVariation(TerrainMaterialGpu material, TerrainPlane plane)
{
    if (material.albedo == kTerrainNoTexture)
    {
        return 1.0f;
    }
    const Texture2D<float4> texture = ResourceDescriptorHeap[NonUniformResourceIndex(material.albedo)];
    uint width, height, mipCount;
    texture.GetDimensions(0u, width, height, mipCount);
    const float3 kLuminance = float3(0.299f, 0.587f, 0.114f);
    const float average = max(dot(texture.SampleLevel(gSurfaceSampler, 0.5f, float(mipCount - 1u)).rgb, kLuminance), 1e-3f);
    const float coarseLevel = float(max(int(mipCount) - kTerrainMacroMipsFromLast, 0));

    // 大きさごとに回して、細かい画像と模様の向きを揃えない
    const float2x2 rotationA = float2x2(0.8660254f, -0.5f, 0.5f, 0.8660254f);
    const float2x2 rotationB = float2x2(0.2588190f, 0.9659258f, -0.9659258f, 0.2588190f);
    const float2 uvA = mul(plane.uv, rotationA) / kTerrainMacroScaleA + 0.37f;
    const float2 uvB = mul(plane.uv, rotationB) / kTerrainMacroScaleB + 0.71f;
    const float a = dot(texture.SampleLevel(gSurfaceSampler, uvA, coarseLevel).rgb, kLuminance);
    const float b = dot(texture.SampleLevel(gSurfaceSampler, uvB, coarseLevel).rgb, kLuminance);
    return clamp(pow((a / average) * (b / average), kTerrainMacroContrast), 0.5f, 1.6f);
}

/// @brief 材質の画像を 1 つの面で読む（六角タイルと大きい大きさの明暗の印に従う）
TerrainPlaneSample SampleTerrainPlane(TerrainMaterialGpu material, TerrainPlane plane)
{
    TerrainPlaneSample result;
    if ((gSurfaceFlags & kTerrainSurfaceHexTiling) != 0u)
    {
        result = SampleTerrainPlaneHex(material, plane);
    }
    else
    {
        result = SampleTerrainPlaneOnce(material, plane.uv, plane.duvdx, plane.duvdy);
    }
    if ((gSurfaceFlags & kTerrainSurfaceMacro) != 0u)
    {
        result.albedo *= SampleTerrainMacroVariation(material, plane);
    }
    result.tangentNormal.xy *= material.normalStrength;
    return result;
}

/// @brief 世界の位置から面の uv を作る
TerrainPlane MakeTerrainPlane(float2 position, float2 dpdx, float2 dpdy, float inverseTileSize)
{
    TerrainPlane plane;
    plane.uv = position * inverseTileSize;
    plane.duvdx = dpdx * inverseTileSize;
    plane.duvdy = dpdy * inverseTileSize;
    return plane;
}

/// @brief 面から読んだ値を、法線を世界の向きにして地表の値にする
TerrainSurfaceSample ToTerrainSurfaceSample(TerrainPlaneSample plane, float3 worldNormal)
{
    TerrainSurfaceSample result;
    result.albedo = plane.albedo;
    result.normal = normalize(worldNormal);
    result.roughness = plane.roughness;
    result.occlusion = plane.occlusion;
    result.height = plane.height;
    return result;
}

/// @brief 2 つの地表の値を混ぜる
TerrainSurfaceSample LerpTerrainSurface(TerrainSurfaceSample a, TerrainSurfaceSample b, float t)
{
    TerrainSurfaceSample result;
    result.albedo = lerp(a.albedo, b.albedo, t);
    result.normal = normalize(lerp(a.normal, b.normal, t));
    result.roughness = lerp(a.roughness, b.roughness, t);
    result.occlusion = lerp(a.occlusion, b.occlusion, t);
    result.height = lerp(a.height, b.height, t);
    return result;
}

/// @brief 上の材質の割合を、2 つの高さで出っ張った方を先に出すように直す
/// @param strength 0 で割合のまま、1 で高さだけで決める
float TerrainHeightBlendWeight(float lowerHeight, float upperHeight, float upperWeight, float strength)
{
    const float lower = lowerHeight + (1.0f - upperWeight);
    const float upper = upperHeight + upperWeight;
    const float top = max(lower, upper) - kTerrainHeightBlendDepth;
    const float lowerPart = max(lower - top, 0.0f);
    const float upperPart = max(upper - top, 0.0f);
    return lerp(upperWeight, upperPart / max(lowerPart + upperPart, 1e-5f), saturate(strength));
}

/// @brief 同じ材質の 2 つの向きの読みを混ぜる割合（高さで混ぜる印があれば、出っ張った方を先に出す）
float TerrainProjectionWeight(float heightA, float heightB, float weight)
{
    return (gSurfaceFlags & kTerrainSurfaceHeightBlend) != 0u ? TerrainHeightBlendWeight(heightA, heightB, weight, 1.0f) : weight;
}

/// @brief 材質を読む。緩い所は真上から、急な斜面は横の 2 方向から当てる
/// @param positionDx・positionDy 世界の位置の画面の微分（材質ごとの分岐の外で求めた値）
TerrainSurfaceSample SampleTerrainMaterial(
    uint materialIndex, float3 position, float3 positionDx, float3 positionDy, float3 geometricNormal)
{
    const TerrainMaterialGpu material = gMaterials[materialIndex];
    const float cliff = (gSurfaceFlags & kTerrainSurfaceCliff) != 0u
        ? 1.0f - smoothstep(kTerrainCliffFullCos, kTerrainCliffStartCos, geometricNormal.y) : 0.0f;

    TerrainSurfaceSample top = (TerrainSurfaceSample)0;
    if (cliff < 1.0f)
    {
        // 真上から：画像の x・y（下向き）は世界の x・z
        const TerrainPlane plane = MakeTerrainPlane(position.xz, positionDx.xz, positionDy.xz, material.inverseTileSize);
        const TerrainPlaneSample sample = SampleTerrainPlane(material, plane);
        const float3 t = sample.tangentNormal;
        top = ToTerrainSurfaceSample(sample, float3(geometricNormal.x + t.x, abs(t.z) * geometricNormal.y, geometricNormal.z + t.y));
    }
    TerrainSurfaceSample side = (TerrainSurfaceSample)0;
    if (cliff > 0.0f)
    {
        // 横から：X の面は画像の x が世界の z、Z の面は世界の x。画像の y（下向き）は世界の -y
        const float2 facing = pow(abs(geometricNormal.xz), 4.0f);
        const float zShare = facing.y / max(facing.x + facing.y, 1e-5f);
        TerrainSurfaceSample sideX = (TerrainSurfaceSample)0;
        TerrainSurfaceSample sideZ = (TerrainSurfaceSample)0;
        if (zShare < 0.99f)
        {
            const float2 p = float2(position.z, -position.y);
            const TerrainPlane plane = MakeTerrainPlane(p, float2(positionDx.z, -positionDx.y), float2(positionDy.z, -positionDy.y), material.inverseTileSize);
            const TerrainPlaneSample sample = SampleTerrainPlane(material, plane);
            const float3 t = sample.tangentNormal;
            sideX = ToTerrainSurfaceSample(sample, float3(abs(t.z) * geometricNormal.x, geometricNormal.y - t.y, geometricNormal.z + t.x));
        }
        if (zShare > 0.01f)
        {
            const float2 p = float2(position.x, -position.y);
            const TerrainPlane plane = MakeTerrainPlane(p, float2(positionDx.x, -positionDx.y), float2(positionDy.x, -positionDy.y), material.inverseTileSize);
            const TerrainPlaneSample sample = SampleTerrainPlane(material, plane);
            const float3 t = sample.tangentNormal;
            sideZ = ToTerrainSurfaceSample(sample, float3(geometricNormal.x + t.x, geometricNormal.y - t.y, abs(t.z) * geometricNormal.z));
        }
        if (zShare <= 0.01f)
        {
            side = sideX;
        }
        else if (zShare >= 0.99f)
        {
            side = sideZ;
        }
        else
        {
            side = LerpTerrainSurface(sideX, sideZ, TerrainProjectionWeight(sideX.height, sideZ.height, zShare));
        }
    }

    TerrainSurfaceSample result;
    if (cliff <= 0.0f)
    {
        result = top;
    }
    else if (cliff >= 1.0f)
    {
        result = side;
    }
    else
    {
        result = LerpTerrainSurface(top, side, TerrainProjectionWeight(top.height, side.height, cliff));
    }
    result.albedo *= material.tint;
    return result;
}

/// @brief 地表を読む。近くは材質の画像を混ぜ、遠くは色の図で塗る
TerrainSurfaceSample SampleTerrainSurface(float3 surfacePosition, float3 geometricNormal)
{
    const float2 xz = surfacePosition.xz;
    const float3 positionDx = ddx(surfacePosition);
    const float3 positionDy = ddy(surfacePosition);
    const TerrainSurfaceMix mix = SampleTerrainSurfaceMix(xz);
    const float4 colorMap = SampleTerrainColorMap(xz);

    TerrainSurfaceSample result;
    result.albedo = colorMap.rgb;
    result.normal = geometricNormal;
    result.roughness = lerp(gMaterials[mix.lower].roughnessValue, gMaterials[mix.upper].roughnessValue, mix.upperWeight);
    result.occlusion = 1.0f;
    result.height = 0.5f;

    const float distance = length(surfacePosition - gCameraPosition);
    const float photo = (gSurfaceFlags & kTerrainSurfacePhoto) != 0u
        ? 1.0f - smoothstep(gSurfaceNearDistance - gSurfaceFadeWidth, gSurfaceNearDistance, distance) : 0.0f;
    if (photo > 0.0f)
    {
        TerrainSurfaceSample near = SampleTerrainMaterial(mix.lower, surfacePosition, positionDx, positionDy, geometricNormal);
        if (mix.upperWeight > 0.001f)
        {
            const TerrainSurfaceSample upper = SampleTerrainMaterial(mix.upper, surfacePosition, positionDx, positionDy, geometricNormal);
            float weight = mix.upperWeight;
            if ((gSurfaceFlags & kTerrainSurfaceHeightBlend) != 0u)
            {
                const float strength = 0.5f * (gMaterials[mix.lower].heightBlend + gMaterials[mix.upper].heightBlend);
                weight = TerrainHeightBlendWeight(near.height, upper.height, weight, strength);
            }
            near.albedo = lerp(near.albedo, upper.albedo, weight);
            near.normal = normalize(lerp(near.normal, upper.normal, weight));
            near.roughness = lerp(near.roughness, upper.roughness, weight);
            near.occlusion = lerp(near.occlusion, upper.occlusion, weight);
        }
        result.albedo = lerp(result.albedo, near.albedo, photo);
        result.normal = normalize(lerp(result.normal, near.normal, photo));
        result.roughness = lerp(result.roughness, near.roughness, photo);
        result.occlusion = lerp(result.occlusion, near.occlusion, photo);
    }
    // 凹みで暗くする分は近くも遠くも掛ける
    result.albedo *= colorMap.a;
    return result;
}

#endif // TERRAIN_SURFACE_INCLUDED
