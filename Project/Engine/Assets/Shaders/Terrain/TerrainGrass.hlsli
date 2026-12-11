// ============================================================
// 地形の草の共通部分（TerrainGrass.AS / TerrainGrass.MS / TerrainGrass.PS）
// 葉は世界に固定したいちばん細かい格子の点に 1 枚ずつ置き、点の番号から決めた乱数で形を決める。
// 段 L は間隔を 2^L 倍にした格子で、その点に重なる葉だけを描く（遠くの段に残る葉は近くの段と同じ葉）。
// 葉ごとに「残る最後の段」（点の番号の下位の 0 の bit の数）があり、その段の外側の距離へ近づくと縮めて消す。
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
static const uint kGrassNearSegments = 7;             // 近い段（0・1）の葉の片側の頂点の数（先端を除く）
static const uint kGrassFarSegments = 3;              // 遠い段（2・3）の葉の片側の頂点の数
static const uint kGrassMaxVertices = 240;            // 16 枚 × 15
static const uint kGrassMaxTriangles = 208;           // 16 枚 × 13
static const float kGrassFadeRatio = 0.25f;           // 葉が残る距離のうち、縮めて消す幅の割合
static const float kGrassJitter = 0.9f;               // 点からずらす幅（その葉の段の格子の間隔に対する割合）
static const float kGrassTau = 6.28318531f;
static const float kGrassWrapSeconds = 240.0f;        // 風の時間を折り返す秒数（VertexAnimationParams::kWrapSeconds と同じ）
static const float kGrassPlumeHeightScale = 1.45f;    // 穂を付けた葉の高さの倍率（C++ の kGrassPlumeHeightScale と同じ）
static const float kGrassPlumeStart = 0.5f;           // 穂が始まる位置（根元 0 〜 先端 1）
static const float kGrassClumpPullMax = 0.3f;         // 根元を塊の中心へ寄せる距離の上限 [m]（C++ の kClumpPullMax と同じ）
static const float kGrassMaxBaseLean = 1.2f;          // 根元の傾きの上限 [rad]
static const float kGrassMaxTipLean = 1.9f;           // 先端の傾きの上限 [rad]
static const float kGrassGustLargeSize = 16.0f;       // 風の大きなまだらの大きさ [m]
static const float kGrassGustLargeCells = 48.0f;      // 大きなまだらが風の時間の 1 周で流れる格子の数（3.2m/s）
static const float kGrassGustSmallSize = 4.0f;        // 風の小さなまだらの大きさ [m]
static const float kGrassGustSmallCells = 300.0f;     // 小さなまだらが風の時間の 1 周で流れる格子の数（5m/s）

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
    float translucency;
    float tilt;             // 傾き [rad]
    float tiltVariation;    // 傾きの揺らぎ [rad]
    float clumpHeight;      // 塊ごとの高さの差
    float clumpPull;        // 根元を塊の中心へ寄せる割合
    float clumpAlign;       // 向きを塊で揃える割合
    float clumpSpread;      // 塊の中心から外へ向ける強さ
    float plumeRatio;       // 穂を付ける葉の割合
    float3 plumeColor;      // 穂の色（リニア）
    float padding;
};

cbuffer gGrass : register(b1)
{
    float4 gFrustumPlanes[6];   // 視錐台の平面（xyz = 内向きの法線、w = 距離）
    float4 gGrassLevelDistances;     // 段ごとの外側の距離 [m]（使わない段は最後の段と同じ）
    float gBladeSpacing;        // いちばん細かい葉の格子の間隔 [m]
    float gMaxBladeHeight;      // いちばん高い葉 [m]
    float gGrassTime;           // 風の時間 [s]
    float gGrassPrevTime;       // 前のフレームの風の時間 [s]
    float gWindStrength;        // 風の強さ（1 = 基準の風）
    uint gGrassMaterialCount;   // 材質の枠の数
    float2 gWindDirection;      // 風下の向き（XZ・単位ベクトル）
    uint gGrassLevelCount;           // 段の数（1〜4）
    float gWidthStartDistance;  // 葉を太くし始める距離 [m]（葉が減り始める距離）
    float gGrassTranslucencyScale; // 材質の透けに掛ける倍率
    float gGrassPushRadius;     // カメラの足元の草を押し倒す半径 [m]（0 で押さない）
    float3 gPrevCameraPosition; // 前のフレームのカメラの位置 [m]
    float gGrassViewWiden;      // 横から見て細くなる葉を画面へ向けて太らせる割合
};

/// @brief 描く区画（C++ 側 TerrainGrassChunk と同じ並び）
struct GrassChunk
{
    int2 corner;    // 区画の最小の角（その段の区切りの番号）
    uint level;     // 段
    uint padding;
};

Texture2D<uint> gControlMap : register(t1);                    // 下の材質（bit 0〜4）・上の材質（5〜9）・上の割合（10〜17）・刈った草（18〜25）
Texture2D<float4> gColorMap : register(t2);                    // rgb = 地面の色、a = 凹みで暗くする割合の残り
StructuredBuffer<TerrainGrassGpu> gGrassMaterials : register(t3);
StructuredBuffer<GrassChunk> gGrassChunks : register(t4);
SamplerState gColorMapSampler : register(s0);                  // 端で止める・線形

/// @brief AS から MS へ渡す値
struct GrassPayload
{
    int2 chunk;                                  // 区画の最小の角（その段の区切りの番号）
    uint level;                                  // 段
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
    float4 bladeData : TEXCOORD2;         // x = 透け、y = 幅の位置（−1〜1）、z = 根元 0 〜 先端 1、w = 穂の割合
};

/// @brief 葉 1 枚の値
struct GrassBlade
{
    float3 root;            // 根元 [m]
    float height;           // 高さ [m]
    float2 facing;          // 葉が倒れる向き（XZ・単位）
    float width;            // 幅 [m]
    float tilt;             // 根元の傾き [rad]
    float curl;             // 根元から先端までに曲がる角度 [rad]
    float phase;            // 風の位相 [rad]
    float windStrength;     // 風の効き
    float3 baseColor;       // 根元の色（リニア。地面の色を混ぜた後）
    float3 tipColor;        // 先端の色（リニア）
    float3 plumeColor;      // 穂の色（リニア）
    float plume;            // 穂を付けるなら 1
    float roughness;
    float translucency;
    float occlusion;        // 根元の凹みの暗さ
    float cameraDistance;   // カメラからの水平の距離 [m]
    float3 groundNormal;    // 根元の地面の法線
    float2 push;            // カメラに押されて倒れる向き × 強さ（今のフレーム）
    float2 prevPush;        // 同じ（前のフレーム）
};

/// @brief 葉の中心の線（3 次ベジェの 4 つの制御点）
struct GrassCurve
{
    float3 p0;
    float3 p1;
    float3 p2;
    float3 p3;
};

/// @brief 風の周波数 [Hz] を折り返しの周期で途切れない角速度 [rad/s] にする
float GrassAngularFrequency(float hz)
{
    return kGrassTau * round(hz * kGrassWrapSeconds) / kGrassWrapSeconds;
}

/// @brief カメラの足元の葉を押し倒す向き × 強さ（カメラが地面から高いと押さない）
float2 GetGrassPush(float2 rootXZ, float3 camera)
{
    const float2 away = rootXZ - camera.xz;
    const float gap = length(away);
    if (gGrassPushRadius <= 0.0f || gap >= gGrassPushRadius || gap < 1e-4f)
    {
        return float2(0.0f, 0.0f);
    }
    const float above = camera.y - SampleTerrainHeight(camera.xz);
    const float strength = (1.0f - smoothstep(gGrassPushRadius * 0.3f, gGrassPushRadius, gap)) * (1.0f - smoothstep(2.0f, 3.5f, above));
    return away / gap * strength;
}

/// @brief 風下へ流れるまだらの値のノイズ（0〜1）。風下の向きに period 個の格子で繰り返す
float GetGrassGustNoise(float2 p, float period)
{
    const float2 cell = floor(p);
    const float2 f = p - cell;
    const float2 u = f * f * (3.0f - 2.0f * f);
    const float x0 = cell.x - period * floor(cell.x / period);
    const float x1 = x0 + 1.0f >= period ? 0.0f : x0 + 1.0f;
    const float a = Hash12(float2(x0, cell.y));
    const float b = Hash12(float2(x1, cell.y));
    const float c = Hash12(float2(x0, cell.y + 1.0f));
    const float d = Hash12(float2(x1, cell.y + 1.0f));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

/// @brief その場所の突風の強さ（0〜1）
/// @details 大小 2 つのまだらを風下へ流す。風の時間が 1 周するとまだらがちょうど格子の数だけ進むので、折り返しで途切れない
float GetGrassGust(float2 xz, float time)
{
    const float along = dot(xz, gWindDirection);
    const float side = dot(xz, float2(-gWindDirection.y, gWindDirection.x));
    const float cycle = time / kGrassWrapSeconds;
    const float large = GetGrassGustNoise(
        float2(along / kGrassGustLargeSize - kGrassGustLargeCells * cycle, side / kGrassGustLargeSize), kGrassGustLargeCells);
    const float small = GetGrassGustNoise(
        float2(along / kGrassGustSmallSize - kGrassGustSmallCells * cycle, side / kGrassGustSmallSize + 17.0f), kGrassGustSmallCells);
    return smoothstep(0.25f, 0.85f, large * 0.65f + small * 0.35f);
}

/// @brief 段の葉の格子の間隔 [m]
float GetGrassLevelSpacing(uint level)
{
    return gBladeSpacing * float(1u << level);
}

/// @brief 段の内側の距離 [m]
float GetGrassLevelInner(uint level)
{
    return level == 0u ? 0.0f : gGrassLevelDistances[level - 1u];
}

/// @brief 区切りの最小の角 [m]
float2 GetGrassPatchOrigin(int2 patch, uint level)
{
    return float2(patch) * (GetGrassLevelSpacing(level) * kGrassPatchSide);
}

/// @brief 葉が残る最後の段（点の番号の下位の 0 の bit の数。段の数で止める）
uint GetGrassBladeRank(int2 cell)
{
    return min(min(firstbitlow(uint(cell.x)), firstbitlow(uint(cell.y))), gGrassLevelCount - 1u);
}

/// @brief 葉の根元が区切りの外へずれる幅の上限 [m]（点からのずれと、塊の中心へ寄せる分）
float GetGrassJitterMargin()
{
    return 0.5f * kGrassJitter * gBladeSpacing * float(1u << (gGrassLevelCount - 1u)) + kGrassClumpPullMax;
}

/// @brief 段の葉 1 枚の片側の頂点の数（先端を除く）
uint GetGrassSegments(uint level)
{
    return level >= 2u ? kGrassFarSegments : kGrassNearSegments;
}

/// @brief 制御の図の点から、葉の点の材質の草の値を読む
/// @param pick 0〜1 の乱数。2 つの材質のうち、生える葉の数の割合で片方を選ぶ
/// @param density 2 つの材質の密度を割合で混ぜ、刈った分を引いた値
TerrainGrassGpu LoadGrassMaterial(float2 xz, float pick, out float density)
{
    const float last = gSampleCount - 1.0f;
    const int2 p = int2(clamp(round((xz - gTerrainOriginXZ) / gSampleSpacing), 0.0f, last));
    const uint control = gControlMap.Load(int3(p, 0));
    const uint lower = min(control & 31u, gGrassMaterialCount - 1u);
    const uint upper = min((control >> 5) & 31u, gGrassMaterialCount - 1u);
    const float upperWeight = float((control >> 10) & 255u) / 255.0f;
    const float remaining = 1.0f - float((control >> 18) & 255u) / 255.0f;
    const float upperDensity = gGrassMaterials[upper].density * upperWeight;
    const float mixedDensity = gGrassMaterials[lower].density * (1.0f - upperWeight) + upperDensity;
    density = mixedDensity * remaining;
    return gGrassMaterials[pick * mixedDensity < upperDensity ? upper : lower];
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

/// @brief いちばん細かい格子の点の葉を、段 level で描くなら作る
/// @return 生えない・この段では描かないなら false
bool MakeGrassBlade(int2 cell, uint level, out GrassBlade blade)
{
    blade = (GrassBlade)0;
    const float2 cellF = float2(cell);
    const float3 jitter = Hash32(cellF * 0.5130f + 3.0f);
    const float3 extra = Hash32(cellF * 0.3710f + 97.0f);
    const uint rank = GetGrassBladeRank(cell);
    const float2 xz = (cellF + 0.5f) * gBladeSpacing + (jitter.xy - 0.5f) * (kGrassJitter * GetGrassLevelSpacing(rank));

    // 地形の外には生やさない
    const float2 local = xz - gTerrainOriginXZ;
    if (gGrassMaterialCount == 0u || any(local < 0.0f) || any(local > gTerrainSizeXZ))
    {
        return false;
    }

    // この段の距離の輪に入る葉だけを描き、葉が残る最後の段の外側へ近づくと縮めて消す
    const float distanceToCamera = length(xz - gCameraPosition.xz);
    if (distanceToCamera < GetGrassLevelInner(level) || distanceToCamera >= gGrassLevelDistances[level])
    {
        return false;
    }
    const float end = gGrassLevelDistances[rank];
    const float fade = saturate((end - distanceToCamera) / max(end * kGrassFadeRatio, 1e-3f));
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
    const float3 shape = Hash32(cellF * 0.2290f + 61.0f);

    // 塊の中の位置（0 = 中心、1 = 縁のあたり）
    const float2 away = xz - clumpCenter;
    const float awayLength = length(away);
    const float2 awayDirection = awayLength > 1e-4f ? away / awayLength : float2(0.0f, 0.0f);
    const float edge = saturate(awayLength * material.inverseClumpSize * 1.4f);

    // 根元を塊の中心へ寄せる
    float2 pull = -away * material.clumpPull;
    const float pullLength = length(pull);
    pull *= pullLength > kGrassClumpPullMax ? kGrassClumpPullMax / pullLength : 1.0f;
    const float2 rootXZ = xz + pull;

    // 高さは塊ごとに変え、塊の縁ほど低くし、葉ごとにも揺らす。材質の境で密度が薄い所と、消えていく葉は低くする。穂の葉は伸ばす
    blade.plume = shape.x < material.plumeRatio ? 1.0f : 0.0f;
    const float clumpScale = 1.0f + (clump.x * 2.0f - 1.0f) * material.clumpHeight;
    const float edgeScale = 1.0f - 0.25f * material.clumpSpread * edge;
    const float thinning = lerp(0.4f, 1.0f, saturate(density / max(material.density, 1e-3f)));
    blade.height = lerp(material.heightMin, material.heightMax, jitter.z) * clumpScale * edgeScale * thinning * fade
        * lerp(1.0f, kGrassPlumeHeightScale, blade.plume);

    // 向きは葉ごとの向きと塊の向きを混ぜ、塊の縁ほど外へ向ける
    const float bladeAngle = extra.z * kGrassTau;
    const float clumpAngle = clump.y * kGrassTau;
    float2 facing = lerp(float2(cos(bladeAngle), sin(bladeAngle)), float2(cos(clumpAngle), sin(clumpAngle)), material.clumpAlign);
    facing += awayDirection * (material.clumpSpread * edge);
    blade.facing = length(facing) > 1e-4f ? normalize(facing) : float2(1.0f, 0.0f);

    // 傾きは葉ごとに揺らし、塊の縁ほど外へ倒す。穂の葉は茎を立て、穂の重さで先を垂らす
    const float tilt = max(material.tilt + (shape.y * 2.0f - 1.0f) * material.tiltVariation, 0.0f) + 0.35f * material.clumpSpread * edge;
    blade.tilt = min(tilt * lerp(1.0f, 0.5f, blade.plume), kGrassMaxBaseLean);
    blade.curl = material.bend * lerp(0.7f, 1.3f, jitter.y) * 1.4f + 0.9f * blade.plume;

    // 葉が減っていく分は、残る葉を距離に比べて太くして補う（画面の上の太さがほぼ一定になる）
    const float widen = clamp(distanceToCamera / max(gWidthStartDistance, 1e-3f), 1.0f, float(1u << (gGrassLevelCount - 1u)));

    blade.root = float3(rootXZ.x, SampleTerrainHeight(rootXZ), rootXZ.y);
    blade.groundNormal = ComputeTerrainNormal(rootXZ);
    blade.width = material.width * lerp(0.8f, 1.2f, jitter.x) * widen;
    blade.phase = Hash12(cellF * 0.1910f + 5.0f) * kGrassTau;
    blade.windStrength = material.windStrength;
    blade.cameraDistance = distanceToCamera;

    const float2 uv = ((rootXZ - gTerrainOriginXZ) / gSampleSpacing + 0.5f) / gSampleCount;
    const float4 ground = gColorMap.SampleLevel(gColorMapSampler, uv, 0.0f);
    // 明るさは塊ごとに揺らし、葉ごとにも少し揺らす
    const float variation = (1.0f + (clump.z * 2.0f - 1.0f) * material.colorVariation)
        * (1.0f + (Hash12(cellF * 0.7710f + 19.0f) * 2.0f - 1.0f) * material.colorVariation * 0.5f);
    blade.baseColor = lerp(material.baseColor, ground.rgb, material.groundBlend) * variation;
    blade.tipColor = material.tipColor * variation;
    blade.plumeColor = material.plumeColor * variation;
    // 遠いほど粗くする
    blade.roughness = clamp(material.roughness + 0.25f * saturate(distanceToCamera / gGrassLevelDistances[gGrassLevelCount - 1u]), 0.01f, 1.0f);
    blade.translucency = material.translucency * gGrassTranslucencyScale;
    blade.occlusion = ground.a;
    blade.push = GetGrassPush(rootXZ, gCameraPosition);
    blade.prevPush = GetGrassPush(rootXZ, gPrevCameraPosition);
    return true;
}

/// @brief 傾きのベクトル（XZ の向き × 鉛直からの角度 [rad]）の向きの単位ベクトル
float3 GetGrassLeanDirection(float2 lean)
{
    const float angle = length(lean);
    const float2 direction = angle > 1e-5f ? lean / angle : float2(0.0f, 0.0f);
    float s, c;
    sincos(angle, s, c);
    return float3(direction.x * s, c, direction.y * s);
}

/// @brief 傾きのベクトルの角度を上限で止める
float2 ClampGrassLean(float2 lean, float limit)
{
    const float angle = length(lean);
    return angle > limit ? lean * (limit / angle) : lean;
}

/// @brief 葉の中心の線を、その時の風とカメラの押し倒しで求める
/// @details 根元の傾きから先端の傾きまで一様に曲がる円弧とみなし、葉の長さを保った円弧に近い 3 次ベジェにする
/// @param push カメラに押されて倒れる向き × 強さ
GrassCurve GetGrassBladeCurve(GrassBlade blade, float time, float2 push)
{
    // 風は、風下へ流れていくまだらの突風と、葉ごとの揺れの和。突風の中ほど揺れも大きい
    const float gust = GetGrassGust(blade.root.xz, time);
    const float sway = sin(GrassAngularFrequency(1.1f) * time + blade.phase) * 0.6f
        + sin(GrassAngularFrequency(2.3f) * time + blade.phase * 1.7f) * 0.4f;
    const float wind = gWindStrength * blade.windStrength * (0.12f + 0.7f * gust + (0.06f + 0.12f * gust) * sway) * 1.6f;

    const float2 baseLean = ClampGrassLean(blade.facing * blade.tilt + gWindDirection * (wind * 0.25f) + push * 0.6f, kGrassMaxBaseLean);
    const float2 tipLean = ClampGrassLean(blade.facing * (blade.tilt + blade.curl) + gWindDirection * wind + push * 1.4f, kGrassMaxTipLean);

    // 円弧の弦の長さと、両端の接線の腕の長さ（押された葉は低くする）
    const float bladeLength = blade.height * (1.0f - 0.3f * saturate(dot(push, push)));
    const float turn = max(length(tipLean - baseLean), 1e-3f);
    const float chord = bladeLength * sin(turn * 0.5f) / (turn * 0.5f);
    const float arm = bladeLength * (4.0f / 3.0f) * tan(turn * 0.25f) / turn;

    GrassCurve curve;
    curve.p0 = blade.root;
    curve.p3 = blade.root + GetGrassLeanDirection((baseLean + tipLean) * 0.5f) * chord;
    curve.p1 = curve.p0 + GetGrassLeanDirection(baseLean) * arm;
    curve.p2 = curve.p3 - GetGrassLeanDirection(tipLean) * arm;
    return curve;
}

/// @brief 曲線の点と向き（向きは正規化していない）
float3 EvaluateGrassCurve(GrassCurve curve, float t, out float3 tangent)
{
    const float s = 1.0f - t;
    tangent = 3.0f * s * s * (curve.p1 - curve.p0) + 6.0f * s * t * (curve.p2 - curve.p1) + 3.0f * t * t * (curve.p3 - curve.p2);
    return s * s * s * curve.p0 + 3.0f * s * s * t * curve.p1 + 3.0f * s * t * t * curve.p2 + t * t * t * curve.p3;
}

/// @brief 葉の頂点の、根元 0 〜 先端 1 の位置（曲がりの大きい先端の側へ寄せる）
/// @param vertex 葉の中の頂点の番号（0〜2×segments−1 は左右の組、2×segments は先端）
/// @param segments 片側の頂点の数（先端を除く）
float GetGrassVertexT(uint vertex, uint segments)
{
    return vertex >= segments * 2u ? 1.0f : pow(float(vertex >> 1) / float(segments), 0.75f);
}

/// @brief 葉の幅の半分 [m]
/// @details 根元から少し広がって先端の手前まで幅を保ち、先で細くなる。穂の葉は細い茎の先に、根元の側が太い細長い穂を付ける
float GetGrassHalfWidth(GrassBlade blade, float t)
{
    const float body = pow(1.0f - t, 0.4f) * lerp(0.7f, 1.0f, saturate(t * 6.0f));
    if (blade.plume <= 0.0f)
    {
        return 0.5f * blade.width * body;
    }
    const float head = saturate((t - kGrassPlumeStart) / (1.0f - kGrassPlumeStart));
    const float spindle = sqrt(max(sin(pow(head, 0.6f) * 3.14159265f), 0.0f));
    return 0.5f * blade.width * max(0.35f * body, 1.6f * spindle);
}

/// @brief 穂の色と粗さを混ぜる割合
float GetGrassPlumeWeight(GrassBlade blade, float t)
{
    return blade.plume * smoothstep(kGrassPlumeStart - 0.06f, kGrassPlumeStart + 0.06f, t);
}

/// @brief 穂の色（穂の根元を暗く、先を明るく）
float3 GetGrassPlumeColor(GrassBlade blade, float t)
{
    const float head = saturate((t - kGrassPlumeStart) / (1.0f - kGrassPlumeStart));
    return blade.plumeColor * lerp(0.7f, 1.05f, head);
}

#endif // TERRAIN_GRASS_INCLUDED
