// ============================================================
// DXR 水面共通サーフェス評価
// RTWaterRefraction / RTWaterReflection / RTWaterCaustics から共有する。
//   - Gerstner 経路: EvaluateWaterOffsetGerstner / EvaluateWaterNormalGerstner
//   - FFT Ocean 経路: SampleFFTOceanCascadeDisplacement / SampleFFTOceanCascadeNormal
// どちらを使うかは各シェーダーの IsFFTOceanSurfaceActive() が判定する
// （以前はここに simulationType 分岐と平坦を返す FFT スタブがあり、
//   呼ぶと「波の無い水面」になる罠だったため撤去した）。
// ============================================================
#ifndef RT_WATER_SURFACE_COMMON_HLSLI
#define RT_WATER_SURFACE_COMMON_HLSLI

#include "../Common/GerstnerWave.hlsli"
#include "../Common/FFTOceanCascade.hlsli"
#include "../Common/WaterShoreMesh.hlsli"
#include "../Common/WaterSeaMap.hlsli"
#include "../Common/WaterRippleGrid.hlsli"
#include "../Common/WaterShoreRunup.hlsli"
// ピクセルフットプリントの算出（ScreenUVToNDC / ReconstructWorldPosition）
#include "../../Include/Common/DepthReconstruction.hlsli"

cbuffer WaterSurfaceData : register(b1)
{
    float gSurfaceWaterHeight;
    uint gSurfaceActiveWaveCount;
    float gSurfaceTime;
    uint gSurfaceSimulationType;
    GerstnerWave gSurfaceWaves[GERSTNER_MAX_WAVE_COUNT];
    // ---- FFT 有効情報（Phase 3 で各シェーダー b0 の 3 重定義から一本化）----
    // C++ 側 WaterRayTracingPassBase::WaterSurfaceConstants と一致必須。
    uint gSurfaceFFTOceanEnabled;
    uint gSurfaceFFTOceanResolution;
    // 水面メッシュの頂点グリッド分割数（coverage 判定のメッシュ同一基準化用。
    // 以前は RTWaterCaustics.hlsl に 256 がハードコードされていた）
    float gSurfaceMeshSubdivisions;
    uint gSurfaceRegionValid;              // 0 = 水面メッシュの範囲が分からない
    float2 gSurfaceRegionCenterXZ;         // 水面メッシュのワールド XZ 範囲
    float2 gSurfaceRegionHalfExtentXZ;
    float3 gSurfaceWaveGroupPhase;         // 波群エンベロープの位相のずれ [rad]
    float gSurfaceMaxCrestHeight;          // 描かれる水面が静水面から上がる高さの上限 [m]（0 なら分からない）
    // 岸の細かい格子（WaterShoreMesh.hlsli。範囲は海底の高さと同じ）
    uint gSurfaceShoreMeshEnabled;         // 1 = 範囲の中は岸の格子の三角形で水面を描く
    float gSurfaceShoreMeshSize;           // 範囲の一辺の長さ [m]
    float2 gSurfaceShoreMeshOriginXZ;      // 範囲の XZ の最小の角 [m]
    float gSurfaceShoreMeshCellSize;       // 岸の格子の 1 マスの幅 [m]
    float gSurfaceShoreMeshBlendWidth;     // 範囲の端から内側へ、粗い格子の形から移す幅 [m]
    uint gSurfaceShoreMeshDisplacementSrvIndex; // 岸の格子の頂点の変位（WaterShoreMeshDisplacement.CS）の SRV のヒープの中の番号
    float gSurfaceShoreRunupHeight;        // 浜を駆け上がる勢いの高さの平均 [m]（急な浜で届く高さ。0 = 遡上なし。時刻は gSurfaceTime）
    // 海の範囲マップ（WaterSeaMap.hlsli。地図はシェーダー可視ヒープから番号で引く）
    float2 gSurfaceSeaMapOriginXZ;         // 地図の範囲の XZ の最小の角 [m]
    float gSurfaceSeaMapTexelsPerMeter;    // 1 m あたりのテクセル数
    uint gSurfaceSeaMapSrvIndex;           // 地図の SRV のヒープの中の番号
    uint2 gSurfaceSeaMapResolution;        // 地図の X・Z のテクセル数（0 なら地図なし）
    float gSurfaceSeaMapDepthOffset;       // 今の水面の高さ − 測ったときの水面の高さ [m]
    float gSurfaceFineWaveMeanSquareSlope; // カスケードより細かい波の平均二乗傾斜
    // 水の波紋の格子（WaterRippleGrid.hlsli。面はシェーダー可視ヒープから番号で引く）
    float4 gSurfaceRippleOriginsXZ01;      // 段 0・段 1 の XZ の最小の角 [m]（xy = 段 0・zw = 段 1）
    float2 gSurfaceRippleOrigin2XZ;        // 段 2 の XZ の最小の角 [m]
    float gSurfaceRippleStrength;          // 波紋の高さと傾きに掛ける倍率
    uint gSurfaceRippleSrvIndex;           // 面の SRV のヒープの中の番号
    float3 gSurfaceRippleInvSizes;         // 段ごとの一辺の長さの逆数 [1/m]（0 の段は読まない）
    uint gSurfaceRippleEnabled;            // 1 = 波紋を水面の形と法線へ足す
    float gSurfaceShoreWaveHeight;        // 沖から寄せる波の高さの平均 [m]（0 = 寄せる波なし。時刻は gSurfaceTime）
    // 粗い格子の頂点の変位（WaterCoarseMeshDisplacement.CS。頂点の数が gSurfaceMeshSubdivisions + 1 のときだけ読む）
    uint gSurfaceCoarseMeshDisplacementSrvIndex; // SRV のヒープの中の番号
    uint gSurfaceCoarseMeshVertexCount;    // 一辺の頂点の数（0 = 書いていない）
    // 岸の格子の外を囲む輪（WaterShoreMesh.hlsli。輪 k の 1 マスと一辺の長さは岸の格子の 2^k 倍）
    uint gSurfaceRingCount;                // 描く輪の数（0 = 輪なし）
    float4 gSurfaceRingOriginsXZ01;        // 輪 1・輪 2 の XZ の最小の角 [m]
    float4 gSurfaceRingOriginsXZ23;        // 輪 3・輪 4 の XZ の最小の角 [m]
    uint gSurfaceRingDisplacementSrvIndex; // 輪の頂点の変位（WaterRingMeshDisplacement.CS。スライス k − 1 が輪 k）の SRV のヒープの中の番号
    // 海の範囲マップで波を弱めるときの、カスケードごとの有義波高 [m]（x = カスケード 0 の長い波・z = カスケード 2 の短い波。Gerstner は x だけ）
    float3 gSurfaceSeaMapCascadeWaveHeights;
};

static const uint kWaterSurfaceModelTypeGerstner = 0;
static const uint kWaterSurfaceModelTypeFFTOcean = 1;

/// @brief FFT Ocean 波面テクスチャを使うか（3 シェーダー共通の有効判定）
bool UseFFTOceanSurface()
{
    return gSurfaceSimulationType == kWaterSurfaceModelTypeFFTOcean
        && gSurfaceFFTOceanEnabled != 0
        && gSurfaceFFTOceanResolution > 0;
}

// ============================================================
// ピクセルフットプリント（レイ 1 本が面上で覆う幅）
// レイトレーシングには ddx/ddy が無いため、波面テクスチャの縮小フィルタに使う幅を
// スクリーン空間から明示的に求める。
// ============================================================

/// @brief 同一 NDC 深度の隣接ピクセルから、視線に垂直な断面での 1 ピクセル幅 [m] を返す
float ComputePixelPerpendicularWidth(
    float2 screenUV, float ndcDepth, float2 screenSize, float4x4 invViewProj)
{
    const float2 texel = 1.0f / screenSize;
    const float3 center = ReconstructWorldPosition(
        ScreenUVToNDC(screenUV), ndcDepth, invViewProj);
    const float3 neighborX = ReconstructWorldPosition(
        ScreenUVToNDC(screenUV + float2(texel.x, 0.0f)), ndcDepth, invViewProj);
    const float3 neighborY = ReconstructWorldPosition(
        ScreenUVToNDC(screenUV + float2(0.0f, texel.y)), ndcDepth, invViewProj);
    return max(length(neighborX - center), length(neighborY - center));
}

/// @brief 視線に垂直な幅を、法線 surfaceNormal の面に沿った幅 [m] へ換算する
/// @details かすめ角ほど 1 ピクセルが面上で覆う範囲は広がる。
float ProjectFootprintOntoSurface(
    float perpendicularWidth, float3 rayDirection, float3 surfaceNormal)
{
    return perpendicularWidth / max(abs(dot(rayDirection, surfaceNormal)), 0.05f);
}

/// @brief 海の範囲マップから、波の変位にカスケードごとに掛ける倍率を返す（地図が無ければ 1）
/// @param conservative true なら粗い格子用の値を使う
float3 EvaluateSurfaceSeaMapWaveScale(float2 worldXZ, bool conservative)
{
    if (gSurfaceSeaMapResolution.x == 0)
    {
        return float3(1.0f, 1.0f, 1.0f);
    }
    Texture2D<float4> seaMap = ResourceDescriptorHeap[gSurfaceSeaMapSrvIndex];
    const float4 value = SampleWaterSeaMap(
        seaMap, worldXZ, gSurfaceSeaMapOriginXZ, gSurfaceSeaMapTexelsPerMeter, gSurfaceSeaMapResolution);
    return ComputeWaterSeaMapCascadeWaveScale(
        value, conservative, gSurfaceSeaMapDepthOffset, gSurfaceSeaMapCascadeWaveHeights);
}

float3 EvaluateWaterOffsetGerstner(float2 worldXZ)
{
    float3 totalOffset = float3(0.0f, 0.0f, 0.0f);

    [unroll]
    for (uint waveIndex = 0; waveIndex < kMaxGerstnerWaveCount; ++waveIndex)
    {
        if (waveIndex >= gSurfaceActiveWaveCount)
        {
            break;
        }

        totalOffset += EvaluateGerstnerWaveOffset(gSurfaceWaves[waveIndex], gSurfaceTime, worldXZ);
    }

    // Gerstner の水面は粗い格子だけで描く
    return totalOffset * EvaluateSurfaceSeaMapWaveScale(worldXZ, true).x;
}

float3 EvaluateWaterNormalGerstner(float2 worldXZ)
{
    float3 dPdX = float3(1.0f, 0.0f, 0.0f);
    float3 dPdZ = float3(0.0f, 0.0f, 1.0f);

    [unroll]
    for (uint waveIndex = 0; waveIndex < kMaxGerstnerWaveCount; ++waveIndex)
    {
        if (waveIndex >= gSurfaceActiveWaveCount)
        {
            break;
        }

        AccumulateGerstnerWaveDerivatives(
            gSurfaceWaves[waveIndex], gSurfaceTime, worldXZ, dPdX, dPdZ);
    }

    return BuildGerstnerNormal(dPdX, dPdZ);
}

// ------------------------------------------------------------
// FFT Ocean テクスチャ（変位・法線）のバイリニアサンプリング
// FFT Ocean はテクセル解像度が有限のため、Load によるニアレストサンプリングでは
// テクセル境界で法線が階段状に変化し、屈折方向がテクセル単位でジャンプする。
// このジャンプは再投影 UV の飛びとなり、画面上に FFT 解像度グリッドに一致した
// 四角いモザイク状の破綻として現れる。RTWaterRefraction / RTWaterCaustics の
// 両方で同じバイリニア補間を使い、この量子化を避ける。
// ------------------------------------------------------------
uint WrapFFTOceanCoord(int coord, int resolution)
{
    int wrapped = coord % resolution;
    if (wrapped < 0)
    {
        wrapped += resolution;
    }

    return (uint)wrapped;
}

// ============================================================
// マルチスケール・カスケード（Texture2DArray）
// ラスタ描画（FFTWater.VS / Water.PS）と同一の「回転格子系ワールドXZ / パッチ長」写像で
// 各スライスをサンプルして合算する。定数と写像は Common/FFTOceanCascade.hlsli が唯一の情報源。
// ============================================================

/// @brief 配列テクスチャの 1 スライスの 1 つのミップを、ワールドXZ/パッチ長でバイリニアサンプルする
/// @param resolution 読むミップの一辺のテクセル数
float4 SampleFFTOceanArraySliceMip(
    Texture2DArray<float4> textureData, float2 worldXZ, float patchLength, uint slice, uint resolution, uint mip)
{
    const float2 uv = frac(worldXZ / patchLength);
    const float resolutionF = (float)resolution;
    const float2 texelPos = uv * resolutionF - 0.5f.xx;
    const int2 baseCoord = int2(floor(texelPos));
    const float2 fracCoord = frac(texelPos);
    const int wrapResolution = (int)resolution;

    const uint2 p00 = uint2(WrapFFTOceanCoord(baseCoord.x, wrapResolution), WrapFFTOceanCoord(baseCoord.y, wrapResolution));
    const uint2 p10 = uint2(WrapFFTOceanCoord(baseCoord.x + 1, wrapResolution), WrapFFTOceanCoord(baseCoord.y, wrapResolution));
    const uint2 p01 = uint2(WrapFFTOceanCoord(baseCoord.x, wrapResolution), WrapFFTOceanCoord(baseCoord.y + 1, wrapResolution));
    const uint2 p11 = uint2(WrapFFTOceanCoord(baseCoord.x + 1, wrapResolution), WrapFFTOceanCoord(baseCoord.y + 1, wrapResolution));

    const float4 c00 = textureData.Load(int4(p00, slice, mip));
    const float4 c10 = textureData.Load(int4(p10, slice, mip));
    const float4 c01 = textureData.Load(int4(p01, slice, mip));
    const float4 c11 = textureData.Load(int4(p11, slice, mip));

    const float4 cx0 = lerp(c00, c10, fracCoord.x);
    const float4 cx1 = lerp(c01, c11, fracCoord.x);
    return lerp(cx0, cx1, fracCoord.y);
}

/// @brief 配列テクスチャの1スライスをワールドXZ/パッチ長でバイリニアサンプルする
float4 SampleFFTOceanArraySlice(Texture2DArray<float4> textureData, float2 worldXZ, float patchLength, uint slice, uint resolution)
{
    return SampleFFTOceanArraySliceMip(textureData, worldXZ, patchLength, slice, resolution, 0u);
}

/// @brief 水面の形に使うカスケードの変位を合算する
float3 SampleFFTOceanCascadeDisplacement(Texture2DArray<float4> textureData, float2 worldXZ, uint resolution)
{
    const float3 cascadeScale = EvaluateSurfaceSeaMapWaveScale(worldXZ, false);
    float3 displacement = float3(0.0f, 0.0f, 0.0f);
    [unroll]
    for (int c = 0; c < kFFTShapeCascadeCount; ++c)
    {
        const float2 gridXZ = RotateToFFTCascadeGrid(worldXZ, c);
        const float3 d = SampleFFTOceanArraySlice(textureData, gridXZ, kFFTCascadePatch[c], (uint)c, resolution).xyz;
        const float2 horizontal = RotateFromFFTCascadeGrid(float2(d.x, d.z), c);
        displacement += float3(horizontal.x, d.y, horizontal.y) * cascadeScale[c];
    }
    // 波群エンベロープでタイル周期を崩す（ラスタ描画と同一の変調）
    return displacement * ComputeFFTWaveGroupEnvelope(worldXZ, gSurfaceWaveGroupPhase);
}

/// @brief フットプリントに対するカスケードの傾きの残し具合（1=そのまま / 0=外す）
float ComputeFFTCascadeFootprintFade(int cascade, uint resolution, float footprintMeters)
{
    const float texelMeters = max(kFFTCascadePatch[cascade] / (float)max(resolution, 1u), 1.0e-4f);
    return 1.0f - smoothstep(1.0f, 4.0f, footprintMeters / texelMeters);
}

/// @brief 法線の画像の 1 スライスを、足元の幅に合うミップの間を補間して読む（xyz = 符号化した法線・w = ならして消えた傾きの分散）
/// @param footprintMeters このレイが水面上で覆う幅 [m]
float4 SampleFFTOceanNormalFiltered(
    Texture2DArray<float4> normalTex, float2 gridXZ, int cascade, uint resolution, float footprintMeters)
{
    const float patchLength = kFFTCascadePatch[cascade];
    const float texelMeters = patchLength / (float)resolution;
    const float mip = min(log2(max(footprintMeters / texelMeters, 1.0f)), (float)firstbithigh(resolution));
    const uint fineMip = (uint)mip;
    const float coarseWeight = mip - (float)fineMip;

    float4 value = SampleFFTOceanArraySliceMip(
        normalTex, gridXZ, patchLength, (uint)cascade, resolution >> fineMip, fineMip);
    [branch]
    if (coarseWeight > 0.0f)
    {
        const float4 coarse = SampleFFTOceanArraySliceMip(
            normalTex, gridXZ, patchLength, (uint)cascade, resolution >> (fineMip + 1u), fineMip + 1u);
        value = lerp(value, coarse, coarseWeight);
    }
    return value;
}

/// @brief 光を集める波の法線（傾き）を合算したワールド法線を返す
/// @param footprintMeters このレイが水面上で覆う幅 [m]
/// @details 水面の形に使うカスケードに、細かいさざ波を、形のいちばん細かいカスケードの 1 テクセルの幅にならして足す。
///          それより短い波は光を点に散らして網目にならないので入れない。
///          フットプリントがテクセル幅を超えるカスケードは傾きへの寄与をフェードする。
///          ラスタ描画（WaterNormals.hlsli）が ddx/ddy で行う縮小フィルタと同じ形なので、
///          解像できない波長は隣接レイ間で法線が食い違わなくなる。
float3 SampleFFTOceanCascadeNormal(
    Texture2DArray<float4> textureData, float2 worldXZ, uint resolution, float footprintMeters)
{
    float2 slope = float2(0.0f, 0.0f);
    [unroll]
    for (int c = 0; c < kFFTShapeCascadeCount; ++c)
    {
        const float fade = ComputeFFTCascadeFootprintFade(c, resolution, footprintMeters);
        const float2 gridXZ = RotateToFFTCascadeGrid(worldXZ, c);
        const float3 enc = SampleFFTOceanArraySlice(textureData, gridXZ, kFFTCascadePatch[c], (uint)c, resolution).xyz;
        const float3 nLocal = normalize(enc * 2.0f - 1.0f);
        // 回転格子系の傾きをワールドへ逆回転してから合算する
        slope += RotateFromFFTCascadeGrid(nLocal.xz / max(nLocal.y, 1.0e-3f), c) * fade;
    }

    const int finestShape = kFFTShapeCascadeCount - 1;
    const int fine = kFFTShapeCascadeCount;
    const float fineFade = ComputeFFTCascadeFootprintFade(fine, resolution, footprintMeters);
    [branch]
    if (fineFade > 0.0f)
    {
        // 形のいちばん細かいカスケードと 1 テクセルの幅がいちばん近いミップ
        const uint mip = (uint)round(log2(kFFTCascadePatch[finestShape] / kFFTCascadePatch[fine]));
        const float3 enc = SampleFFTOceanArraySliceMip(
            textureData, RotateToFFTCascadeGrid(worldXZ, fine), kFFTCascadePatch[fine],
            (uint)fine, resolution >> mip, mip).xyz;
        const float3 nLocal = normalize(enc * 2.0f - 1.0f);
        slope += RotateFromFFTCascadeGrid(nLocal.xz / max(nLocal.y, 1.0e-3f), fine) * fineFade;
    }

    // 波群エンベロープ: 変位と同じ変調を傾きへ掛けて波面の幾何と一致させる
    slope *= ComputeFFTWaveGroupEnvelope(worldXZ, gSurfaceWaveGroupPhase);
    float3 n = normalize(float3(slope.x, 1.0f, slope.y));
    return n.y < 0.0f ? -n : n;
}

/// @brief 全カスケード（細かいさざ波を含む）の法線を、足元の幅でならして合算したワールド法線を返す
/// @param baseXZ 変位前の格子上の位置
/// @param unresolvedMeanSquareSlope ならして法線から消えた傾きの分散
/// @details 描いた水面の法線（WaterNormals.hlsli の ResolveSurfaceNormal）と同じ波・同じミップを読む
float3 SampleFFTOceanFilteredNormal(
    Texture2DArray<float4> normalTex, float2 baseXZ, uint resolution, float footprintMeters,
    out float unresolvedMeanSquareSlope)
{
    float2 slope = float2(0.0f, 0.0f);
    unresolvedMeanSquareSlope = 0.0f;
    [unroll]
    for (int c = 0; c < kFFTCascadeCount; ++c)
    {
        const float4 texel = SampleFFTOceanNormalFiltered(
            normalTex, RotateToFFTCascadeGrid(baseXZ, c), c, resolution, footprintMeters);
        const float3 nLocal = normalize(texel.xyz * 2.0f - 1.0f);
        slope += RotateFromFFTCascadeGrid(nLocal.xz / max(nLocal.y, 1.0e-3f), c);
        unresolvedMeanSquareSlope += max(texel.w, 0.0f);
    }
    const float envelope = ComputeFFTWaveGroupEnvelope(baseXZ, gSurfaceWaveGroupPhase);
    slope *= envelope;
    unresolvedMeanSquareSlope *= envelope * envelope;
    return normalize(float3(slope.x, 1.0f, slope.y));
}

// ============================================================
// 方式選択つきの波面評価（Gerstner / FFT を b1 の情報で自動選択）
// 以前は同型のラッパーが 3 シェーダーに 6 個複製されていた。
// テクスチャは引数で受ける（このヘッダーにリソース宣言を置くと、
// 参照しないシェーダー側に未参照宣言が残り lib_6_6 の Trace が 2 倍になる既知問題）。
// ============================================================

/// @brief 波面の変位（水平＋高さ）を評価する
float3 EvaluateWaterOffset(Texture2DArray<float4> displacementTex, float2 worldXZ)
{
    if (!UseFFTOceanSurface())
    {
        return EvaluateWaterOffsetGerstner(worldXZ);
    }
    return SampleFFTOceanCascadeDisplacement(displacementTex, worldXZ, gSurfaceFFTOceanResolution);
}

/// @brief 水面メッシュの頂点 1 点の FFT の波の変位（格子の間隔で解像できるカスケード＋波群エンベロープ＋海の範囲マップの倍率。
///        沖から寄せる波と波紋は含めない）
/// @param vertexSpacing           頂点の格子の間隔 [m]
/// @param geometryVerticesPerWave 波の帯を形に入れる重みのしきい値（ComputeFFTGeometryCascadeWeight）
float3 SampleMeshVertexFFTDisplacement(
    Texture2DArray<float4> displacementTex, float2 baseXZ, float vertexSpacing, float2 geometryVerticesPerWave)
{
    const bool conservative = UseConservativeWaterSeaMap(vertexSpacing, gSurfaceSeaMapTexelsPerMeter);
    const float3 cascadeScale = EvaluateSurfaceSeaMapWaveScale(baseXZ, conservative);
    float3 disp = 0.0f.xxx;
    [unroll]
    for (int c = 0; c < kFFTShapeCascadeCount; ++c)
    {
        const float weight = ComputeFFTGeometryCascadeWeight(c, vertexSpacing, geometryVerticesPerWave) * cascadeScale[c];
        if (weight <= 0.0f)
        {
            continue;
        }
        const float2 gridXZ = RotateToFFTCascadeGrid(baseXZ, c);
        const float3 d = SampleFFTOceanArraySlice(
            displacementTex, gridXZ, kFFTCascadePatch[c], (uint)c, gSurfaceFFTOceanResolution).xyz;
        const float2 horizontal = RotateFromFFTCascadeGrid(float2(d.x, d.z), c);
        disp += float3(horizontal.x, d.y, horizontal.y) * weight;
    }
    disp *= ComputeFFTWaveGroupEnvelope(baseXZ, gSurfaceWaveGroupPhase);
    return disp;
}

/// @brief SampleMeshVertexFFTDisplacement（波の帯を形に入れる重みは既定のしきい値）
float3 SampleMeshVertexFFTDisplacement(Texture2DArray<float4> displacementTex, float2 baseXZ, float vertexSpacing)
{
    return SampleMeshVertexFFTDisplacement(displacementTex, baseXZ, vertexSpacing, kFFTGeometryVerticesPerWave);
}

/// @brief 水面メッシュの頂点 1 点の波の変位（FFT の波＋沖から寄せる波。波紋は含めない）
/// @param vertexSpacing           頂点の格子の間隔 [m]
/// @param geometryVerticesPerWave 波の帯を形に入れる重みのしきい値（ComputeFFTGeometryCascadeWeight）
/// @param shoreWaveSlope          沖から寄せる波の傾き（∂高さ/∂x, ∂高さ/∂z）
/// @param crestFoam               砕ける直前から峰の頂に出る泡の被覆率
float3 SampleMeshVertexWaveDisplacement(
    Texture2DArray<float4> displacementTex, float2 baseXZ, float vertexSpacing, float2 geometryVerticesPerWave,
    out float2 shoreWaveSlope, out float crestFoam)
{
    float3 disp = SampleMeshVertexFFTDisplacement(displacementTex, baseXZ, vertexSpacing, geometryVerticesPerWave);
    shoreWaveSlope = float2(0.0f, 0.0f);
    crestFoam = 0.0f;
    // 沖から寄せる波（FFTWater.VS の GetSeaMapWaveScale と同じ式）
    if (gSurfaceSeaMapResolution.x != 0 && gSurfaceShoreWaveHeight > 0.0f)
    {
        Texture2D<float4> seaMap = ResourceDescriptorHeap[gSurfaceSeaMapSrvIndex];
        const float4 value = SampleWaterSeaMap(
            seaMap, baseXZ, gSurfaceSeaMapOriginXZ, gSurfaceSeaMapTexelsPerMeter, gSurfaceSeaMapResolution);
        if (!IsWaterSeaMapBasin(value.x))
        {
            const bool conservative = UseConservativeWaterSeaMap(vertexSpacing, gSurfaceSeaMapTexelsPerMeter);
            const float4 field = SampleShoreWaveField(
                seaMap, baseXZ, gSurfaceSeaMapOriginXZ, gSurfaceSeaMapTexelsPerMeter, gSurfaceSeaMapResolution);
            const float clearance = (conservative ? value.w : value.y) - gSurfaceSeaMapDepthOffset;
            float2 shoreWaveOffset;
            const float3 shoreWave = EvaluateShoreWave(
                seaMap, gSurfaceSeaMapOriginXZ, gSurfaceSeaMapTexelsPerMeter, gSurfaceSeaMapResolution, gSurfaceSeaMapDepthOffset,
                value.x + gSurfaceSeaMapDepthOffset, clearance, field,
                gSurfaceTime, gSurfaceShoreWaveHeight, vertexSpacing, baseXZ, crestFoam, shoreWaveOffset);
            disp += float3(shoreWaveOffset.x, shoreWave.x, shoreWaveOffset.y);
            shoreWaveSlope = shoreWave.yz;
        }
    }
    return disp;
}

/// @brief SampleMeshVertexWaveDisplacement（波の帯を形に入れる重みは既定のしきい値）
float3 SampleMeshVertexWaveDisplacement(
    Texture2DArray<float4> displacementTex, float2 baseXZ, float vertexSpacing,
    out float2 shoreWaveSlope, out float crestFoam)
{
    return SampleMeshVertexWaveDisplacement(
        displacementTex, baseXZ, vertexSpacing, kFFTGeometryVerticesPerWave, shoreWaveSlope, crestFoam);
}

/// @brief 水面メッシュの頂点 1 点の波の変位（傾きと泡を使わない呼び出し用）
float3 SampleMeshVertexWaveDisplacement(Texture2DArray<float4> displacementTex, float2 baseXZ, float vertexSpacing)
{
    float2 unusedSlope;
    float unusedFoam;
    return SampleMeshVertexWaveDisplacement(displacementTex, baseXZ, vertexSpacing, unusedSlope, unusedFoam);
}

/// @brief 水面の頂点に足す波紋の高さ [m]（FFTWater.VS・Water.VS と同じ式）
/// @param drawnXZ 頂点が描かれる位置のワールド XZ [m]
/// @param vertexSpacing 頂点の格子の間隔 [m]（ComputeRippleGeometryLevelWeight）
float EvaluateSurfaceRippleVertexHeight(float2 drawnXZ, float vertexSpacing)
{
    if (gSurfaceRippleEnabled == 0)
    {
        return 0.0f;
    }
    Texture2DArray<float4> ripple = ResourceDescriptorHeap[gSurfaceRippleSrvIndex];
    return EvaluateRippleVertexHeight(
        ripple, drawnXZ, vertexSpacing,
        gSurfaceRippleOriginsXZ01, gSurfaceRippleOrigin2XZ, gSurfaceRippleInvSizes, gSurfaceRippleStrength);
}

/// @brief 水面の頂点に足す波紋の高さと、そのうち物が起こした波紋の高さ [m]（x = 全部・y = 物が起こした分）
/// @param drawnXZ 頂点が描かれる位置のワールド XZ [m]
/// @param vertexSpacing 頂点の格子の間隔 [m]（ComputeRippleGeometryLevelWeight）
float2 EvaluateSurfaceRippleVertexHeights(float2 drawnXZ, float vertexSpacing)
{
    if (gSurfaceRippleEnabled == 0)
    {
        return float2(0.0f, 0.0f);
    }
    Texture2DArray<float4> ripple = ResourceDescriptorHeap[gSurfaceRippleSrvIndex];
    return EvaluateRippleVertexHeights(
        ripple, drawnXZ, vertexSpacing,
        gSurfaceRippleOriginsXZ01, gSurfaceRippleOrigin2XZ, gSurfaceRippleInvSizes, gSurfaceRippleStrength);
}

/// @brief 水面メッシュの頂点 1 点の変位（xyz）と、その高さに入っている物が起こした波紋の高さ（w）
/// @details 変位は FFTWater.VS の SampleVertexDisplacement と同じ式（波の変位＋描かれる位置の波紋の高さ）
/// @param vertexSpacing           頂点の格子の間隔 [m]
/// @param geometryVerticesPerWave 波の帯を形に入れる重みのしきい値（ComputeFFTGeometryCascadeWeight）
/// @param shoreWaveSlope          沖から寄せる波の傾き（∂高さ/∂x, ∂高さ/∂z）
/// @param crestFoam               砕ける直前から峰の頂に出る泡の被覆率
float4 SampleMeshVertexDisplacementAndObjectRipple(
    Texture2DArray<float4> displacementTex, float2 baseXZ, float vertexSpacing, float2 geometryVerticesPerWave,
    out float2 shoreWaveSlope, out float crestFoam)
{
    float3 disp = SampleMeshVertexWaveDisplacement(
        displacementTex, baseXZ, vertexSpacing, geometryVerticesPerWave, shoreWaveSlope, crestFoam);
    const float2 ripple = EvaluateSurfaceRippleVertexHeights(baseXZ + disp.xz, vertexSpacing);
    disp.y += ripple.x;
    return float4(disp, ripple.y);
}

/// @brief SampleMeshVertexDisplacementAndObjectRipple（波の帯を形に入れる重みは既定のしきい値）
float4 SampleMeshVertexDisplacementAndObjectRipple(
    Texture2DArray<float4> displacementTex, float2 baseXZ, float vertexSpacing,
    out float2 shoreWaveSlope, out float crestFoam)
{
    return SampleMeshVertexDisplacementAndObjectRipple(
        displacementTex, baseXZ, vertexSpacing, kFFTGeometryVerticesPerWave, shoreWaveSlope, crestFoam);
}

/// @brief 水面メッシュの頂点 1 点の変位（xyz）と、その高さに入っている物が起こした波紋の高さ（w）（傾きと泡を使わない呼び出し用）
float4 SampleMeshVertexDisplacementAndObjectRipple(
    Texture2DArray<float4> displacementTex, float2 baseXZ, float vertexSpacing, float2 geometryVerticesPerWave)
{
    float2 unusedSlope;
    float unusedFoam;
    return SampleMeshVertexDisplacementAndObjectRipple(
        displacementTex, baseXZ, vertexSpacing, geometryVerticesPerWave, unusedSlope, unusedFoam);
}

/// @brief 水面メッシュの頂点 1 点の変位（xyz）と、その高さに入っている物が起こした波紋の高さ（w）（傾きと泡を使わない呼び出し用）
float4 SampleMeshVertexDisplacementAndObjectRipple(Texture2DArray<float4> displacementTex, float2 baseXZ, float vertexSpacing)
{
    return SampleMeshVertexDisplacementAndObjectRipple(displacementTex, baseXZ, vertexSpacing, kFFTGeometryVerticesPerWave);
}

/// @brief 水面メッシュの頂点 1 点の変位（FFTWater.VS の SampleVertexDisplacement と同じ式: 波の変位＋描かれる位置の波紋の高さ）
/// @param vertexSpacing 頂点の格子の間隔 [m]
float3 SampleMeshVertexDisplacement(Texture2DArray<float4> displacementTex, float2 baseXZ, float vertexSpacing)
{
    return SampleMeshVertexDisplacementAndObjectRipple(displacementTex, baseXZ, vertexSpacing).xyz;
}

/// @brief 粗い格子（水面メッシュの PlaneMeshGenerator の部分）の XZ の最小の角と 1 マスの幅
void GetCoarseMeshGrid(out float2 gridOrigin, out float2 cellSize)
{
    gridOrigin = gSurfaceRegionCenterXZ - gSurfaceRegionHalfExtentXZ;
    cellSize = max((2.0f * gSurfaceRegionHalfExtentXZ) / max(gSurfaceMeshSubdivisions, 1.0f), 1.0e-4f.xx);
}

/// @brief 粗い格子の頂点の間隔 [m]
float GetCoarseMeshVertexSpacing()
{
    float2 gridOrigin;
    float2 cellSize;
    GetCoarseMeshGrid(gridOrigin, cellSize);
    return max(cellSize.x, cellSize.y);
}

/// @brief 粗い格子の頂点 (i, j) の変位前の位置
float2 GetCoarseMeshVertexBaseXZ(uint2 vertexIndex)
{
    float2 gridOrigin;
    float2 cellSize;
    GetCoarseMeshGrid(gridOrigin, cellSize);
    return gridOrigin + float2(vertexIndex) * cellSize;
}

/// @brief 粗い格子の頂点の値を書いたテクスチャ（WaterCoarseMeshDisplacement.CS）を今の格子に使えるか
bool UseCoarseMeshVertexTexture()
{
    return gSurfaceCoarseMeshVertexCount != 0
        && gSurfaceCoarseMeshVertexCount == (uint)round(gSurfaceMeshSubdivisions) + 1u;
}

/// @brief 粗い格子の頂点の値を書いたテクスチャから、変位前の位置の値を三角形で補間して返す
/// @param coarseDisplacement テクセル (i, j) が粗い格子の頂点 (i, j) の変位と物が起こした波紋の高さ
/// @details 三角形の分け方は FindWaterGridTriangle と同じ（各マスの対角は (1,0)-(0,1)）。格子の外は端のマスを延ばす
float4 InterpolateCoarseMeshVertex(Texture2D<float4> coarseDisplacement, float2 baseXZ)
{
    float2 gridOrigin;
    float2 cellSize;
    GetCoarseMeshGrid(gridOrigin, cellSize);
    const float cellCount = (float)(gSurfaceCoarseMeshVertexCount - 1u);
    const float2 gridCoord = (baseXZ - gridOrigin) / cellSize;
    const float2 cellIndex = clamp(floor(gridCoord), 0.0f, cellCount - 1.0f);
    const float2 f = gridCoord - cellIndex;
    const int2 cell = int2(cellIndex);

    const float4 d10 = coarseDisplacement.Load(int3(cell + int2(1, 0), 0));
    const float4 d01 = coarseDisplacement.Load(int3(cell + int2(0, 1), 0));
    if (f.x + f.y <= 1.0f)
    {
        const float4 d00 = coarseDisplacement.Load(int3(cell, 0));
        return d00 * (1.0f - f.x - f.y) + d10 * f.x + d01 * f.y;
    }
    const float4 d11 = coarseDisplacement.Load(int3(cell + int2(1, 1), 0));
    return d11 * (f.x + f.y - 1.0f) + d10 * (1.0f - f.y) + d01 * (1.0f - f.x);
}

/// @brief 粗い格子の三角形で補間した、変位前の位置の変位（xyz）と物が起こした波紋の高さ（w）
/// @details 頂点の値を書いたテクスチャがあれば読み、無ければ 3 頂点で評価する
float4 SampleCoarseMeshTriangle(Texture2DArray<float4> displacementTex, float2 baseXZ)
{
    if (UseCoarseMeshVertexTexture())
    {
        Texture2D<float4> coarseDisplacement = ResourceDescriptorHeap[gSurfaceCoarseMeshDisplacementSrvIndex];
        return InterpolateCoarseMeshVertex(coarseDisplacement, baseXZ);
    }
    float2 gridOrigin;
    float2 cellSize;
    GetCoarseMeshGrid(gridOrigin, cellSize);
    const float coarseSpacing = max(cellSize.x, cellSize.y);
    const WaterGridTriangle tri = FindWaterGridTriangle(baseXZ, gridOrigin, cellSize);
    return SampleMeshVertexDisplacementAndObjectRipple(displacementTex, tri.corner0, coarseSpacing) * tri.weights.x
        + SampleMeshVertexDisplacementAndObjectRipple(displacementTex, tri.corner1, coarseSpacing) * tri.weights.y
        + SampleMeshVertexDisplacementAndObjectRipple(displacementTex, tri.corner2, coarseSpacing) * tri.weights.z;
}

/// @brief 岸の格子の頂点を寄せる水面メッシュの範囲（FFTWater.VS の ClampShoreMeshVertexToSurface に渡す範囲と同じ）
/// @details 水面メッシュの範囲が分からないときは岸の格子の範囲を返す
void GetShoreMeshSurfaceBounds(out float2 surfaceMinXZ, out float2 surfaceMaxXZ)
{
    if (gSurfaceRegionValid == 0)
    {
        surfaceMinXZ = gSurfaceShoreMeshOriginXZ;
        surfaceMaxXZ = gSurfaceShoreMeshOriginXZ + gSurfaceShoreMeshSize;
        return;
    }
    surfaceMinXZ = gSurfaceRegionCenterXZ - gSurfaceRegionHalfExtentXZ;
    surfaceMaxXZ = gSurfaceRegionCenterXZ + gSurfaceRegionHalfExtentXZ;
}

/// @brief 段 level（0 = 岸の格子、k = 輪 k）の 1 マスの幅 [m]
float GetSurfaceMeshLevelCellSize(uint level)
{
    return gSurfaceShoreMeshCellSize * GetWaterMeshLevelScale(level);
}

/// @brief 段 level（0 = 岸の格子、k = 輪 k）の範囲の XZ の最小の角と一辺の長さ [m]
void GetSurfaceMeshLevelWindow(uint level, out float2 originXZ, out float size)
{
    GetWaterMeshLevelWindow(level, gSurfaceShoreMeshOriginXZ, gSurfaceShoreMeshSize,
        gSurfaceRingOriginsXZ01, gSurfaceRingOriginsXZ23, originXZ, size);
}

/// @brief 描く輪の数
uint GetSurfaceRingCount()
{
    return gSurfaceShoreMeshEnabled != 0 && gSurfaceRegionValid != 0 ? min(gSurfaceRingCount, kWaterMeshRingMaxCount) : 0u;
}

/// @brief 段 level（0 = 岸の格子、k = 輪 k）の範囲の端から内側へ、外側の段の三角形の形から移す幅 [m]
float GetSurfaceMeshLevelBlendWidth(uint level)
{
    if (level == 0u)
    {
        return gSurfaceShoreMeshBlendWidth;
    }
    if (level >= GetSurfaceRingCount())
    {
        return GetCoarseMeshVertexSpacing();
    }
    return kWaterMeshRingBlendCells * GetSurfaceMeshLevelCellSize(level + 1u);
}

/// @brief 段 level（0 = 岸の格子、k = 輪 k）の外側の段の三角形で補間した、変位前の位置の変位（xyz）と物が起こした波紋の高さ（w）
/// @details 外側の段が輪なら、その三角形の 3 頂点（水面メッシュの範囲へ寄せる）の値をその場で評価する
float4 SampleOuterMeshLevelTriangle(Texture2DArray<float4> displacementTex, uint level, float2 baseXZ)
{
    const uint outer = level + 1u;
    if (outer > GetSurfaceRingCount())
    {
        return SampleCoarseMeshTriangle(displacementTex, baseXZ);
    }
    float2 originXZ;
    float size;
    GetSurfaceMeshLevelWindow(outer, originXZ, size);
    const float cellSize = GetSurfaceMeshLevelCellSize(outer);
    float2 surfaceMinXZ;
    float2 surfaceMaxXZ;
    GetShoreMeshSurfaceBounds(surfaceMinXZ, surfaceMaxXZ);
    const WaterGridTriangle tri = FindWaterGridTriangle(baseXZ, originXZ, cellSize.xx);
    return SampleMeshVertexDisplacementAndObjectRipple(displacementTex,
            ClampShoreMeshVertexToSurface(tri.corner0, surfaceMinXZ, surfaceMaxXZ), cellSize,
            kWaterMeshRingGeometryVerticesPerWave) * tri.weights.x
        + SampleMeshVertexDisplacementAndObjectRipple(displacementTex,
            ClampShoreMeshVertexToSurface(tri.corner1, surfaceMinXZ, surfaceMaxXZ), cellSize,
            kWaterMeshRingGeometryVerticesPerWave) * tri.weights.y
        + SampleMeshVertexDisplacementAndObjectRipple(displacementTex,
            ClampShoreMeshVertexToSurface(tri.corner2, surfaceMinXZ, surfaceMaxXZ), cellSize,
            kWaterMeshRingGeometryVerticesPerWave) * tri.weights.z;
}

/// @brief 岸の格子の頂点 1 点の変位（xyz）と、その高さに入っている物が起こした波紋の高さ（w）
/// @details 範囲の端ほど、外側の段（輪 1 か粗い格子）の三角形で補間した値へ寄せる
/// @param shoreWaveSlope 沖から寄せる波の傾き（岸の格子の頂点の値）
/// @param shoreBreakFoam x = 砕けた波の泡の被覆率（峰の頂の泡と、段と浜を上がる水の泡の大きい方）、
///                       y = 段と浜を上がる水の泡を描く度合い（沖から寄せる波と浜を駆け上がる水があるとき、範囲の中で 1・端ほど 0）
/// @param runupFlow      浜を上がる膜が運ぶ水の粒の水平のずれ [m]（EvaluateShoreRunupLift。範囲の端ほど 0 へ寄せる）
float4 SampleShoreMeshVertexDisplacementAndObjectRipple(
    Texture2DArray<float4> displacementTex, float2 baseXZ, out float2 shoreWaveSlope, out float2 shoreBreakFoam,
    out float2 runupFlow)
{
    float crestFoam;
    float4 fine = SampleMeshVertexDisplacementAndObjectRipple(
        displacementTex, baseXZ, gSurfaceShoreMeshCellSize, shoreWaveSlope, crestFoam);
    float runupFoam = 0.0f;
    runupFlow = float2(0.0f, 0.0f);
    if (gSurfaceSeaMapResolution.x != 0)
    {
        Texture2D<float4> seaMap = ResourceDescriptorHeap[gSurfaceSeaMapSrvIndex];
        fine.y += EvaluateShoreRunupLift(seaMap, baseXZ, gSurfaceSeaMapOriginXZ, gSurfaceSeaMapTexelsPerMeter,
            gSurfaceSeaMapResolution, gSurfaceSeaMapDepthOffset, gSurfaceTime, gSurfaceShoreRunupHeight,
            gSurfaceShoreWaveHeight, runupFoam, runupFlow);
    }
    const float blend = ComputeShoreMeshBlend(
        baseXZ, gSurfaceShoreMeshOriginXZ, gSurfaceShoreMeshSize, gSurfaceShoreMeshBlendWidth);
    const float runupFoamWeight =
        (gSurfaceShoreWaveHeight > 0.0f && gSurfaceShoreRunupHeight > 0.0f) ? saturate(blend) : 0.0f;
    shoreBreakFoam = float2(max(crestFoam, runupFoam * runupFoamWeight), runupFoamWeight);
    runupFlow *= saturate(blend);
    if (blend >= 1.0f || gSurfaceRegionValid == 0)
    {
        return fine;
    }
    return lerp(SampleOuterMeshLevelTriangle(displacementTex, 0u, baseXZ), fine, blend);
}

/// @brief 輪 ring の頂点 1 点の変位（xyz）と、その高さに入っている物が起こした波紋の高さ（w）
/// @details 範囲の端ほど、外側の段（外側の輪か粗い格子）の三角形で補間した値へ寄せる
/// @param shoreWaveSlope 沖から寄せる波の傾き（輪の頂点の値）
/// @param crestFoam      砕ける直前から峰の頂に出る泡の被覆率（輪の頂点の値）
float4 SampleRingMeshVertexDisplacementAndObjectRipple(
    Texture2DArray<float4> displacementTex, uint ring, float2 baseXZ, out float2 shoreWaveSlope, out float crestFoam)
{
    const float4 fine = SampleMeshVertexDisplacementAndObjectRipple(displacementTex, baseXZ,
        GetSurfaceMeshLevelCellSize(ring), kWaterMeshRingGeometryVerticesPerWave, shoreWaveSlope, crestFoam);
    float2 originXZ;
    float size;
    GetSurfaceMeshLevelWindow(ring, originXZ, size);
    const float blend = ComputeShoreMeshBlend(baseXZ, originXZ, size, GetSurfaceMeshLevelBlendWidth(ring));
    if (blend >= 1.0f)
    {
        return fine;
    }
    return lerp(SampleOuterMeshLevelTriangle(displacementTex, ring, baseXZ), fine, blend);
}

/// @brief 岸の格子の頂点 1 点の、浜を上がった膜の濡れ跡（x = 砂の暗さ・y = 砂のつや [0,1]、z = 今の静水面からの砂の高さ [m]）
/// @details 範囲の端ほど暗さとつやを 0 へ寄せる（SampleShoreMeshVertexDisplacementAndObjectRipple が粗い格子の形へ移す幅）
float3 SampleShoreMeshVertexSwashWetness(float2 baseXZ)
{
    if (gSurfaceSeaMapResolution.x == 0)
    {
        return float3(0.0f, 0.0f, 0.0f);
    }
    Texture2D<float4> seaMap = ResourceDescriptorHeap[gSurfaceSeaMapSrvIndex];
    float3 wetness = EvaluateSwashWetness(seaMap, baseXZ, gSurfaceSeaMapOriginXZ, gSurfaceSeaMapTexelsPerMeter,
        gSurfaceSeaMapResolution, gSurfaceSeaMapDepthOffset, gSurfaceTime, gSurfaceShoreRunupHeight);
    if (gSurfaceRegionValid != 0)
    {
        wetness.xy *= saturate(ComputeShoreMeshBlend(
            baseXZ, gSurfaceShoreMeshOriginXZ, gSurfaceShoreMeshSize, gSurfaceShoreMeshBlendWidth));
    }
    return wetness;
}

/// @brief 岸の格子の頂点 (i, j) の変位前の位置（FFTWater.VS と同じく水面メッシュの範囲へ寄せる）
float2 GetShoreMeshVertexBaseXZ(uint2 vertexIndex)
{
    float2 surfaceMinXZ;
    float2 surfaceMaxXZ;
    GetShoreMeshSurfaceBounds(surfaceMinXZ, surfaceMaxXZ);
    return ClampShoreMeshVertexToSurface(
        gSurfaceShoreMeshOriginXZ + float2(vertexIndex) * gSurfaceShoreMeshCellSize, surfaceMinXZ, surfaceMaxXZ);
}

/// @brief 輪 ring の頂点 (i, j) の変位前の位置（FFTWater.VS と同じく水面メッシュの範囲へ寄せる）
float2 GetRingMeshVertexBaseXZ(uint ring, uint2 vertexIndex)
{
    float2 surfaceMinXZ;
    float2 surfaceMaxXZ;
    GetShoreMeshSurfaceBounds(surfaceMinXZ, surfaceMaxXZ);
    float2 originXZ;
    float size;
    GetSurfaceMeshLevelWindow(ring, originXZ, size);
    return ClampShoreMeshVertexToSurface(
        originXZ + float2(vertexIndex) * GetSurfaceMeshLevelCellSize(ring), surfaceMinXZ, surfaceMaxXZ);
}

/// @brief 岸の格子で、描かれた位置から変位前の格子上の位置を求めるときに水平変位をたどり直す回数
static const int kShoreMeshInverseIterations = 2;

/// @brief 段の頂点の格子で、変位前の位置を含む三角形の 3 頂点の番号と重み
struct WaterMeshVertexTriangle
{
    int2 vertex0;
    int2 vertex1;
    int2 vertex2;
    float3 weights;
};

/// @brief 段の頂点の格子で、変位前の位置を含む三角形を返す
/// @param originXZ 段の範囲の XZ の最小の角 [m]
/// @param size     段の範囲の一辺の長さ [m]
/// @param cellSize 段の 1 マスの幅 [m]
/// @details 三角形の分け方は FindWaterGridTriangle と同じ（各マスの対角は (1,0)-(0,1)）。
///          頂点は水面メッシュの範囲へ寄せてあるので、範囲の端にかかるマスは範囲の中の部分へ縮めて補間する
WaterMeshVertexTriangle FindMeshLevelVertexTriangle(float2 originXZ, float size, float cellSize, float2 baseXZ)
{
    const float cellCount = round(size / cellSize);

    // 頂点を寄せた範囲（格子の座標）
    float2 surfaceMinXZ;
    float2 surfaceMaxXZ;
    GetShoreMeshSurfaceBounds(surfaceMinXZ, surfaceMaxXZ);
    const float2 gridMin = max((surfaceMinXZ - originXZ) / cellSize, 0.0f);
    const float2 gridMax = min((surfaceMaxXZ - originXZ) / cellSize, cellCount);

    const float2 gridCoord = clamp((baseXZ - originXZ) / cellSize, gridMin, gridMax);
    const float2 cellIndex = clamp(floor(gridCoord), 0.0f, cellCount - 1.0f);
    const float2 cellMin = max(cellIndex, gridMin);
    const float2 cellMax = min(cellIndex + 1.0f, gridMax);
    const float2 f = saturate((gridCoord - cellMin) / max(cellMax - cellMin, 1.0e-6f));
    const int2 cell = int2(cellIndex);

    WaterMeshVertexTriangle tri;
    tri.vertex1 = cell + int2(1, 0);
    tri.vertex2 = cell + int2(0, 1);
    if (f.x + f.y <= 1.0f)
    {
        tri.vertex0 = cell;
        tri.weights = float3(1.0f - f.x - f.y, f.x, f.y);
    }
    else
    {
        tri.vertex0 = cell + int2(1, 1);
        tri.weights = float3(f.x + f.y - 1.0f, 1.0f - f.y, 1.0f - f.x);
    }
    return tri;
}

/// @brief 岸の格子の頂点の値を書いたテクスチャから、変位前の位置の値を三角形で補間して返す
/// @param shoreDisplacement テクセル (i, j) が岸の格子の頂点 (i, j) の変位と物が起こした波紋の高さ（WaterShoreMeshDisplacement.CS）
float4 InterpolateShoreMeshVertex(Texture2D<float4> shoreDisplacement, float2 baseXZ)
{
    const WaterMeshVertexTriangle tri = FindMeshLevelVertexTriangle(
        gSurfaceShoreMeshOriginXZ, gSurfaceShoreMeshSize, gSurfaceShoreMeshCellSize, baseXZ);
    return shoreDisplacement.Load(int3(tri.vertex0, 0)) * tri.weights.x
        + shoreDisplacement.Load(int3(tri.vertex1, 0)) * tri.weights.y
        + shoreDisplacement.Load(int3(tri.vertex2, 0)) * tri.weights.z;
}

/// @brief 輪の頂点の値を書いたテクスチャから、変位前の位置の値を三角形で補間して返す
/// @param ringDisplacement スライス ring − 1 のテクセル (i, j) が輪 ring の頂点 (i, j) の変位と物が起こした波紋の高さ
///                         （WaterRingMeshDisplacement.CS）
float4 InterpolateRingMeshVertex(Texture2DArray<float4> ringDisplacement, uint ring, float2 baseXZ)
{
    float2 originXZ;
    float size;
    GetSurfaceMeshLevelWindow(ring, originXZ, size);
    const WaterMeshVertexTriangle tri = FindMeshLevelVertexTriangle(
        originXZ, size, GetSurfaceMeshLevelCellSize(ring), baseXZ);
    const int slice = (int)ring - 1;
    return ringDisplacement.Load(int4(tri.vertex0, slice, 0)) * tri.weights.x
        + ringDisplacement.Load(int4(tri.vertex1, slice, 0)) * tri.weights.y
        + ringDisplacement.Load(int4(tri.vertex2, slice, 0)) * tri.weights.z;
}

/// @brief 変位前の位置を描く段（0 = 岸の格子、k = 輪 k、kWaterMeshLevelCoarse = 粗い格子）
uint FindDrawnMeshLevel(float2 baseXZ)
{
    if (gSurfaceShoreMeshEnabled == 0)
    {
        return kWaterMeshLevelCoarse;
    }
    if (IsInsideShoreMesh(baseXZ, gSurfaceShoreMeshOriginXZ, gSurfaceShoreMeshSize))
    {
        return 0u;
    }
    const uint ringCount = GetSurfaceRingCount();
    [loop]
    for (uint ring = 1u; ring <= ringCount; ++ring)
    {
        float2 originXZ;
        float size;
        GetSurfaceMeshLevelWindow(ring, originXZ, size);
        if (IsInsideShoreMesh(baseXZ, originXZ, size))
        {
            return ring;
        }
    }
    return kWaterMeshLevelCoarse;
}

/// @brief 変位前の位置を描く段の頂点の間隔 [m]
float GetDrawnMeshVertexSpacing(float2 baseXZ)
{
    const uint level = FindDrawnMeshLevel(baseXZ);
    return level < kWaterMeshLevelCoarse ? GetSurfaceMeshLevelCellSize(level) : GetCoarseMeshVertexSpacing();
}

/// @brief 岸の格子の頂点の変位を書いたテクスチャから、変位前の位置の変位を三角形で補間して返す
float3 InterpolateShoreMeshDisplacement(Texture2D<float4> shoreDisplacement, float2 baseXZ)
{
    return InterpolateShoreMeshVertex(shoreDisplacement, baseXZ).xyz;
}

/// @brief ラスタライザが実際に描く水面の高さ（基準面からのオフセット）と、そのうち物が起こした波紋の高さを返す
/// @details 水面メッシュの頂点（WaterSurfaceMeshGenerator の格子）でだけ変位を評価し、
///          ラスタライザと同じ三角形で補間する。岸の格子の範囲の中は岸の格子、その外は輪、さらに外は粗い格子の三角形。
///          Gerstner は波と波紋の高さをその点で評価する。x = 高さ・y = 物が起こした波紋の高さ
/// @param baseXZ その点に描かれる水面の、変位前の格子上の位置（格子が分からないときと Gerstner は worldXZ）
float2 EvaluateDrawnSurfaceHeightAndObjectRipple(
    Texture2DArray<float4> displacementTex, float2 worldXZ, out float2 baseXZ)
{
    baseXZ = worldXZ;
    const float coarseSpacing = GetCoarseMeshVertexSpacing();
    if (!UseFFTOceanSurface())
    {
        const float2 ripple = EvaluateSurfaceRippleVertexHeights(worldXZ, coarseSpacing);
        return float2(EvaluateWaterOffsetGerstner(worldXZ).y + ripple.x, ripple.y);
    }
    if (gSurfaceRegionValid == 0)
    {
        // 格子が分からないときは頂点の変位をその点で評価する
        return SampleMeshVertexDisplacementAndObjectRipple(displacementTex, worldXZ, coarseSpacing).yw;
    }

    // 粗い格子の FFT の波の水平変位を 1 回だけ逆にたどって、変位前の格子上の位置を求める（沖から寄せる波の前へのずれはたどらない）
    baseXZ = worldXZ - SampleMeshVertexFFTDisplacement(displacementTex, worldXZ, coarseSpacing).xz;

    const uint level = FindDrawnMeshLevel(baseXZ);
    if (level == 0u)
    {
        // 岸の格子は短い波の水平変位も持つので、岸の格子の変位でたどり直す
        Texture2D<float4> shoreDisplacement = ResourceDescriptorHeap[gSurfaceShoreMeshDisplacementSrvIndex];
        [unroll]
        for (int iteration = 0; iteration < kShoreMeshInverseIterations; ++iteration)
        {
            baseXZ = worldXZ - InterpolateShoreMeshDisplacement(shoreDisplacement, baseXZ).xz;
        }
        return InterpolateShoreMeshVertex(shoreDisplacement, baseXZ).yw;
    }
    if (level < kWaterMeshLevelCoarse)
    {
        // 輪も粗い格子より短い波の水平変位を持つので、輪の変位でたどり直す
        Texture2DArray<float4> ringDisplacement = ResourceDescriptorHeap[gSurfaceRingDisplacementSrvIndex];
        [unroll]
        for (int iteration = 0; iteration < kShoreMeshInverseIterations; ++iteration)
        {
            baseXZ = worldXZ - InterpolateRingMeshVertex(ringDisplacement, level, baseXZ).xz;
        }
        return InterpolateRingMeshVertex(ringDisplacement, level, baseXZ).yw;
    }
    return SampleCoarseMeshTriangle(displacementTex, baseXZ).yw;
}

/// @brief EvaluateDrawnSurfaceHeightAndObjectRipple（変位前の位置は返さない）
float2 EvaluateDrawnSurfaceHeightAndObjectRipple(Texture2DArray<float4> displacementTex, float2 worldXZ)
{
    float2 unusedBaseXZ;
    return EvaluateDrawnSurfaceHeightAndObjectRipple(displacementTex, worldXZ, unusedBaseXZ);
}

/// @brief ラスタライザが実際に描く水面の高さ（基準面からのオフセット）を返す（EvaluateDrawnSurfaceHeightAndObjectRipple の x）
float EvaluateDrawnSurfaceHeight(Texture2DArray<float4> displacementTex, float2 worldXZ)
{
    return EvaluateDrawnSurfaceHeightAndObjectRipple(displacementTex, worldXZ).x;
}

/// @brief 波紋の傾き（n.xz / n.y）と、フットプリントで傾きから外した分の平均二乗傾斜
float2 EvaluateSurfaceRippleSlope(float2 worldXZ, float footprintMeters, out float unresolvedMeanSquareSlope)
{
    unresolvedMeanSquareSlope = 0.0f;
    if (gSurfaceRippleEnabled == 0)
    {
        return float2(0.0f, 0.0f);
    }
    Texture2DArray<float4> ripple = ResourceDescriptorHeap[gSurfaceRippleSrvIndex];
    return EvaluateRippleSlope(
        ripple, worldXZ, footprintMeters,
        gSurfaceRippleOriginsXZ01, gSurfaceRippleOrigin2XZ, gSurfaceRippleInvSizes, gSurfaceRippleStrength,
        unresolvedMeanSquareSlope);
}

/// @brief 波面のワールド法線を評価する（波紋は描かれた水面の XZ で足す）
/// @param footprintMeters このレイが水面上で覆う幅 [m]（カスケードと波紋の段の縮小フィルタに使う）
float3 EvaluateWaterNormal(Texture2DArray<float4> normalTex, float2 worldXZ, float footprintMeters)
{
    const float3 waveNormal = UseFFTOceanSurface()
        ? SampleFFTOceanCascadeNormal(normalTex, worldXZ, gSurfaceFFTOceanResolution, footprintMeters)
        : EvaluateWaterNormalGerstner(worldXZ);
    if (gSurfaceRippleEnabled == 0)
    {
        return waveNormal;
    }
    float rippleUnresolved;
    const float2 rippleSlope = EvaluateSurfaceRippleSlope(worldXZ, footprintMeters, rippleUnresolved);
    return AddRippleSlopeToNormal(waveNormal, rippleSlope);
}

/// @brief 描いた水面と同じ波のワールド法線を、足元の幅でならして評価する（細かいさざ波を含む。波紋は描かれた水面の XZ で足す）
/// @param baseXZ  変位前の格子上の位置（波の画像を引く。Gerstner は使わない）
/// @param worldXZ 描かれた水面の XZ
/// @param footprintMeters このレイが水面上で覆う幅 [m]
/// @param unresolvedMeanSquareSlope ならして法線から消えた平均二乗傾斜（EvaluateFineWaveMeanSquareSlope は含まない）
float3 EvaluateFilteredWaterNormal(
    Texture2DArray<float4> normalTex, float2 baseXZ, float2 worldXZ, float footprintMeters,
    out float unresolvedMeanSquareSlope)
{
    unresolvedMeanSquareSlope = 0.0f;
    const float3 waveNormal = UseFFTOceanSurface()
        ? SampleFFTOceanFilteredNormal(
            normalTex, baseXZ, gSurfaceFFTOceanResolution, footprintMeters, unresolvedMeanSquareSlope)
        : EvaluateWaterNormalGerstner(worldXZ);
    if (gSurfaceRippleEnabled == 0)
    {
        return waveNormal;
    }
    float rippleUnresolved;
    const float2 rippleSlope = EvaluateSurfaceRippleSlope(worldXZ, footprintMeters, rippleUnresolved);
    unresolvedMeanSquareSlope += rippleUnresolved;
    return AddRippleSlopeToNormal(waveNormal, rippleSlope);
}

/// @brief カスケードより細かい波（さざ波）の平均二乗傾斜を返す
/// @details Gerstner の波面では 0
float EvaluateFineWaveMeanSquareSlope()
{
    return UseFFTOceanSurface() ? gSurfaceFineWaveMeanSquareSlope : 0.0f;
}

// ============================================================
// 失敗理由コード（3 シェーダー共通）
// ============================================================

// 失敗理由コード（[0, 0.5) の範囲。値は旧実装から不変＝デバッグ表示の色対応を維持）。
// 読み手（Water.PS / デバッグ可視化）は alpha >= 0.5 を成功と判定する。
static const float kRTReasonBackground = 1.0f / 255.0f;              // 背景（空）/ ワールド位置なし
static const float kRTReasonNearZeroSceneDistance = 2.0f / 255.0f;
static const float kRTReasonParallelToWater = 3.0f / 255.0f;
static const float kRTReasonInvalidPlaneIntersection = 4.0f / 255.0f;
static const float kRTReasonInvalidBounceVector = 5.0f / 255.0f;     // refract/reflect の結果が無効
static const float kRTReasonTraceMiss = 6.0f / 255.0f;
static const float kRTReasonInvalidClip = 7.0f / 255.0f;
static const float kRTReasonDepthMismatch = 9.0f / 255.0f;

// ============================================================
// スクリーン空間再投影の共通ヘルパー
// ============================================================

/// @brief 画面外へはみ出した距離に応じた対称フェード（画面内は減衰しない）
float ComputeRTScreenBoundsFade(float2 uv, float2 screenSize)
{
    const float2 outsideDistancePixels = abs(uv - saturate(uv)) * screenSize;
    const float outsidePixels = max(outsideDistancePixels.x, outsideDistancePixels.y);
    const float fadeMarginPixels = 32.0f;
    return 1.0f - smoothstep(0.0f, fadeMarginPixels, outsidePixels);
}

/// @brief スカラー診断値のトーンマップ表示（1 - exp(-x·scale)）
float3 VisualizeRTScalar(float value, float displayScale)
{
    const float scaled = 1.0f - exp(-max(value, 0.0f) * max(displayScale, 1.0e-4f));
    return scaled.xxx;
}

/// @brief 描かれる水面の高さの上限 [m]（上限が分からなければ大きな値）
float GetDrawnSurfaceTopHeight()
{
    return gSurfaceMaxCrestHeight > 0.0f ? gSurfaceWaterHeight + gSurfaceMaxCrestHeight : 3.0e38f;
}

/// @brief カメラから sceneDistance 先までの視線が、描かれる水面の高さの上限より上だけを通るか
/// @details 真のとき、RefineWaterSurfaceIntersection の交点はこの区間の外になる
bool IsViewSegmentAboveDrawnSurface(float3 cameraPosition, float3 primaryDir, float sceneDistance)
{
    const float endY = cameraPosition.y + primaryDir.y * sceneDistance;
    return min(cameraPosition.y, endY) > GetDrawnSurfaceTopHeight();
}

/// @brief フラット水面平面での交点をシードに、固定点反復（3回）で
///        ラスタライザが描く水面（EvaluateDrawnSurfaceHeight）との交点を求める（屈折・反射で完全同一のロジック）
/// @param waterBaseXZ 交点に描かれる水面の、変位前の格子上の位置
/// @return シードが有限値なら true。waterPos に精密化後の交点が入る
bool RefineWaterSurfaceIntersection(
    Texture2DArray<float4> displacementTex,
    float3 cameraPosition,
    float3 primaryDir,
    float sceneDistance,
    out float3 waterPos,
    out float2 waterBaseXZ)
{
    waterPos = 0.0f.xxx;
    waterBaseXZ = 0.0f.xx;

    // 呼び出し側で |primaryDir.y| > 1e-5 は保証済み
    const float denom = primaryDir.y;

    // フラット平面（波なし）での交点は、あくまで反復解法の初期値（シード）に過ぎない。
    // シード段階で 0 < t < sceneDistance を厳密に要求すると、カメラ直下の近い/浅い
    // ジオメトリでフラット高さの誤差が相対的に大きくなり有効な交点まで弾かれる
    // （「カメラを近づけるとカメラ下側の屈折が消える」既知バグ）。判定は精密化後に行う。
    const float tSurfaceSeed = (gSurfaceWaterHeight - cameraPosition.y) / denom;
    if (!isfinite(tSurfaceSeed))
    {
        return false;
    }
    const float tSeedClamped = clamp(tSurfaceSeed, 0.0f, sceneDistance);

    waterPos = cameraPosition + primaryDir * tSeedClamped;
    float safeDenom = denom;
    if (abs(safeDenom) < 1.0e-4f)
    {
        safeDenom = (safeDenom < 0.0f) ? -1.0e-4f : 1.0e-4f;
    }
    [unroll]
    for (int iteration = 0; iteration < 3; ++iteration)
    {
        const float surfaceY = gSurfaceWaterHeight
            + EvaluateDrawnSurfaceHeightAndObjectRipple(displacementTex, waterPos.xz, waterBaseXZ).x;
        const float deltaY = waterPos.y - surfaceY;
        const float3 correction = primaryDir * (deltaY / safeDenom);
        waterPos -= correction;
        waterBaseXZ -= correction.xz;
    }
    return true;
}

#endif // RT_WATER_SURFACE_COMMON_HLSLI
