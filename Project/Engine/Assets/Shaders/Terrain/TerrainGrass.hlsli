// ============================================================
// 地形の草の共通部分（TerrainGrass.AS / TerrainGrass.MS / TerrainGrass.PS）
// 葉は世界に固定した格子の点に 1 枚ずつ置き、点の番号から決めた乱数で形を決める。
// 4×4 枚を 1 つの区切り（MS の 1 組）、8×8 の区切りを 1 つの区画（AS の 1 組）にする。
// ============================================================
#ifndef TERRAIN_GRASS_INCLUDED
#define TERRAIN_GRASS_INCLUDED

#include "TerrainCommon.hlsli"
#include "../Include/Common/Hash.hlsli"

static const uint kGrassPatchSide = 4;                // 区切りの一辺の葉の数
static const uint kGrassBladesPerPatch = 16;          // 区切りの葉の数
static const uint kGrassChunkPatchSide = 8;           // 区画の一辺の区切りの数
static const uint kGrassPatchesPerChunk = 64;         // 区画の区切りの数
static const uint kGrassBladeSegments = 7;            // 葉の片側の頂点の数（先端を除く）
static const uint kGrassVerticesPerBlade = 15;        // 片側 7 つ × 2 と先端
static const uint kGrassTrianglesPerBlade = 13;       // 四角 6 つ × 2 と先端
static const uint kGrassMaxVertices = 240;            // 16 枚 × 15
static const uint kGrassMaxTriangles = 208;           // 16 枚 × 13
static const float kGrassTau = 6.28318531f;
static const float kGrassWrapSeconds = 240.0f;        // 風の時間を折り返す秒数（VertexAnimationParams::kWrapSeconds と同じ）

/// @brief 材質 1 つ分の草の値（C++ 側 TerrainGrassGpu と同じ並び）
struct TerrainGrassGpu
{
    float density;
    float heightMin;
    float heightMax;
    float width;
    float bend;
    float inverseClumpSize;
    float windStrength;
    float groundBlend;
    float3 baseColor;       // リニア
    float colorVariation;
    float3 tipColor;        // リニア
    float roughness;
};

cbuffer gGrass : register(b1)
{
    float4 gFrustumPlanes[6];   // 視錐台の平面（xyz = 内向きの法線、w = 距離）
    float gBladeSpacing;        // 葉の格子の間隔 [m]
    float gGrassDistance;       // 草を描く距離 [m]
    float gGrassFadeWidth;      // 端で葉を縮めて消す幅 [m]
    float gMaxBladeHeight;      // いちばん高い葉 [m]
    float gGrassTime;           // 風の時間 [s]
    float gGrassPrevTime;       // 前のフレームの風の時間 [s]
    float gWindStrength;        // 風の強さ（1 = 基準の風）
    uint gGrassMaterialCount;   // 材質の枠の数
    float2 gWindDirection;      // 風下の向き（XZ・単位ベクトル）
    float2 gGrassPadding;
};

Texture2D<uint> gControlMap : register(t1);                    // 下の材質（bit 0〜4）・上の材質（5〜9）・上の割合（10〜17）
Texture2D<float4> gColorMap : register(t2);                    // rgb = 地面の色、a = 凹みで暗くする割合の残り
StructuredBuffer<TerrainGrassGpu> gGrassMaterials : register(t3);
StructuredBuffer<int2> gGrassChunks : register(t4);            // 描く区画の最小の角（区切りの番号）
SamplerState gColorMapSampler : register(s0);                  // 端で止める・線形

/// @brief AS から MS へ渡す値
struct GrassPayload
{
    int2 chunk;                                  // 区画の最小の角（区切りの番号）
    uint patches[kGrassPatchesPerChunk];         // 描く区切りの、区画の中の番号
};

/// @brief MS から PS へ渡す頂点
struct GrassVertex
{
    float4 position : SV_POSITION;
    float4 normalRoughness : NORMAL0;     // xyz = 法線（カメラ側の面の向きを地面の法線へ寄せた物）、w = 粗さ
    float4 colorOcclusion : COLOR0;       // rgb = 色（リニア）、a = AO
    float4 clipCurrent : TEXCOORD0;
    float4 clipPrev : TEXCOORD1;
};

/// @brief 葉 1 枚の値
struct GrassBlade
{
    float3 root;            // 根元 [m]
    float height;           // 高さ [m]
    float2 facing;          // 葉が倒れる向き（XZ・単位）
    float width;            // 根元の幅 [m]
    float bend;             // 垂れ具合
    float phase;            // 風の位相 [rad]
    float windStrength;     // 風の効き
    float3 baseColor;       // 根元の色（リニア。地面の色を混ぜた後）
    float3 tipColor;        // 先端の色（リニア）
    float roughness;
    float occlusion;        // 根元の凹みの暗さ
    float3 groundNormal;    // 根元の地面の法線
};

/// @brief 風の周波数 [Hz] を折り返しの周期で途切れない角速度 [rad/s] にする
float GrassAngularFrequency(float hz)
{
    return kGrassTau * round(hz * kGrassWrapSeconds) / kGrassWrapSeconds;
}

/// @brief 区切りの最小の角 [m]
float2 GetGrassPatchOrigin(int2 patch)
{
    return float2(patch) * (gBladeSpacing * kGrassPatchSide);
}

/// @brief 制御の図の点から、葉の点の材質の草の値を読む
/// @param pick 0〜1 の乱数。2 つの材質のうち、生える葉の数の割合で片方を選ぶ
/// @param density 2 つの材質の密度を割合で混ぜた値
TerrainGrassGpu LoadGrassMaterial(float2 xz, float pick, out float density)
{
    const float last = gSampleCount - 1.0f;
    const int2 p = int2(clamp(round((xz - gTerrainOriginXZ) / gSampleSpacing), 0.0f, last));
    const uint control = gControlMap.Load(int3(p, 0));
    const uint lower = min(control & 31u, gGrassMaterialCount - 1u);
    const uint upper = min((control >> 5) & 31u, gGrassMaterialCount - 1u);
    const float upperWeight = float((control >> 10) & 255u) / 255.0f;
    const float upperDensity = gGrassMaterials[upper].density * upperWeight;
    density = gGrassMaterials[lower].density * (1.0f - upperWeight) + upperDensity;
    return gGrassMaterials[pick * density < upperDensity ? upper : lower];
}

/// @brief 塊（ボロノイの区画）を探す
/// @param center 塊の中心 [m]
/// @return 塊ごとの乱数
float3 FindGrassClump(float2 xz, float inverseClumpSize, out float2 center)
{
    const float2 p = xz * inverseClumpSize;
    const float2 cell = floor(p);
    float best = 1e9f;
    float2 bestCell = cell;
    float2 bestPoint = cell + 0.5f;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            const float2 neighbor = cell + float2(x, y);
            const float2 featurePoint = neighbor + Hash32(neighbor * 0.7310f + 11.0f).xy;
            const float2 d = featurePoint - p;
            const float distanceSq = dot(d, d);
            if (distanceSq < best)
            {
                best = distanceSq;
                bestCell = neighbor;
                bestPoint = featurePoint;
            }
        }
    }
    center = bestPoint / inverseClumpSize;
    return Hash32(bestCell * 1.3170f + 41.0f);
}

/// @brief 格子の点の葉を作る
/// @return 生えなければ false
bool MakeGrassBlade(int2 cell, out GrassBlade blade)
{
    blade = (GrassBlade)0;
    const float2 cellF = float2(cell);
    const float3 jitter = Hash32(cellF * 0.5130f + 3.0f);
    const float3 extra = Hash32(cellF * 0.3710f + 97.0f);
    const float2 xz = (cellF + 0.5f + (jitter.xy - 0.5f) * 0.9f) * gBladeSpacing;

    // 地形の外・描く距離の外には生やさない
    const float2 local = xz - gTerrainOriginXZ;
    if (gGrassMaterialCount == 0u || any(local < 0.0f) || any(local > gTerrainSizeXZ))
    {
        return false;
    }
    const float distanceToCamera = length(xz - gCameraPosition.xz);
    const float fade = saturate((gGrassDistance - distanceToCamera) / max(gGrassFadeWidth, 1e-3f));
    if (fade <= 0.0f)
    {
        return false;
    }

    float density;
    const TerrainGrassGpu material = LoadGrassMaterial(xz, extra.x, density);
    if (extra.y >= density)
    {
        return false;
    }

    float2 clumpCenter;
    const float3 clump = FindGrassClump(xz, material.inverseClumpSize, clumpCenter);

    // 高さは塊で揃え、葉ごとに少し揺らす。材質の境で密度が薄い所と、描く距離の端では低くする
    const float heightRandom = lerp(clump.x, jitter.z, 0.35f);
    const float thinning = lerp(0.4f, 1.0f, saturate(density / max(material.density, 1e-3f)));
    blade.height = lerp(material.heightMin, material.heightMax, heightRandom) * thinning * fade;

    // 向きは葉ごとの向き・塊の向き・塊の中心から外へ、を混ぜる
    const float bladeAngle = extra.z * kGrassTau;
    const float clumpAngle = clump.y * kGrassTau;
    const float2 away = xz - clumpCenter;
    const float awayLength = length(away);
    float2 facing = float2(cos(bladeAngle), sin(bladeAngle)) * 0.6f + float2(cos(clumpAngle), sin(clumpAngle)) * 0.4f;
    facing += awayLength > 1e-4f ? away / awayLength * 0.6f : float2(0.0f, 0.0f);
    blade.facing = length(facing) > 1e-4f ? normalize(facing) : float2(1.0f, 0.0f);

    blade.root = float3(xz.x, SampleTerrainHeight(xz), xz.y);
    blade.groundNormal = ComputeTerrainNormal(xz);
    blade.width = material.width * lerp(0.8f, 1.2f, jitter.x);
    blade.bend = material.bend * lerp(0.7f, 1.3f, jitter.y);
    blade.phase = Hash12(cellF * 0.1910f + 5.0f) * kGrassTau;
    blade.windStrength = material.windStrength;

    const float2 uv = ((xz - gTerrainOriginXZ) / gSampleSpacing + 0.5f) / gSampleCount;
    const float4 ground = gColorMap.SampleLevel(gColorMapSampler, uv, 0.0f);
    // 明るさは塊ごとに揺らし、葉ごとにも少し揺らす
    const float variation = (1.0f + (clump.z * 2.0f - 1.0f) * material.colorVariation)
        * (1.0f + (Hash12(cellF * 0.7710f + 19.0f) * 2.0f - 1.0f) * material.colorVariation * 0.5f);
    blade.baseColor = lerp(material.baseColor, ground.rgb, material.groundBlend) * variation;
    blade.tipColor = material.tipColor * variation;
    blade.roughness = material.roughness;
    blade.occlusion = ground.a;
    return true;
}

/// @brief 葉の曲線の 3 つの制御点（根元・曲がり・先端）を、その時の風で求める
void GetGrassBladeCurve(GrassBlade blade, float time, out float3 p0, out float3 p1, out float3 p2)
{
    // 風は、ゆっくり流れていく突風と、葉ごとの揺れの和
    const float along = dot(blade.root.xz, gWindDirection);
    const float gust = 0.5f + 0.5f * sin(along * 0.35f - GrassAngularFrequency(0.4f) * time);
    const float sway = sin(GrassAngularFrequency(1.1f) * time + blade.phase) * 0.6f
        + sin(GrassAngularFrequency(2.3f) * time + blade.phase * 1.7f) * 0.4f;
    const float wind = gWindStrength * blade.windStrength;

    float2 lean = blade.facing * (blade.bend * 0.7f);
    lean += gWindDirection * wind * (0.15f + 0.35f * gust + 0.12f * sway);
    const float leanLength = length(lean);
    lean *= leanLength > 0.9f ? 0.9f / leanLength : 1.0f;

    const float h = blade.height;
    p0 = blade.root;
    p2 = blade.root + float3(lean.x * h, sqrt(1.0f - dot(lean, lean)) * h, lean.y * h);
    p1 = blade.root + float3(lean.x * h * 0.25f, h * 0.65f, lean.y * h * 0.25f);
}

/// @brief 葉の頂点の位置
/// @param vertex 葉の中の頂点の番号（0〜13 は左右の組、14 は先端）
/// @param t 根元 0 〜 先端 1
/// @param tangent 曲線の向き（正規化していない）
float3 GetGrassBladeVertex(GrassBlade blade, uint vertex, float time, out float t, out float3 tangent)
{
    float3 p0, p1, p2;
    GetGrassBladeCurve(blade, time, p0, p1, p2);
    const bool isTip = vertex >= kGrassVerticesPerBlade - 1u;
    t = isTip ? 1.0f : float(vertex >> 1) / float(kGrassBladeSegments);
    const float s = 1.0f - t;
    const float3 center = s * s * p0 + 2.0f * s * t * p1 + t * t * p2;
    tangent = 2.0f * s * (p1 - p0) + 2.0f * t * (p2 - p1);
    if (isTip)
    {
        return center;
    }
    const float3 side = float3(-blade.facing.y, 0.0f, blade.facing.x);
    const float halfWidth = 0.5f * blade.width * pow(s, 0.7f);
    return center + side * ((vertex & 1u) != 0u ? halfWidth : -halfWidth);
}

#endif // TERRAIN_GRASS_INCLUDED
