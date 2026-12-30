#ifndef MANY_LIGHTS_COMMON_HLSLI
#define MANY_LIGHTS_COMMON_HLSLI

// ============================================================
// 大量のライトの照明（ManyLights）のシェーダが共用する定数と部品
// 画素ごとに、効いていそうなライトをくじで選び（Select）、そのライトへ影のレイを撃ち（Trace）、
// 光が届いたライトだけで照らす（Shade）。
// くじを引くのは「くじの画素」で、画面の画素 gSampleScale x gSampleScale 個に 1 つ。
// 升はくじの画素 kManyLightsTileSize x kManyLightsTileSize 個で、ライトの届く升だけを動かす。
// ============================================================

#include "../Include/Common/DepthReconstruction.hlsli"
#include "../Include/Common/Sampling.hlsli"

cbuffer ManyLightsConstants : register(b0)
{
    float4x4 gInvViewProj;       // View * Projection の逆行列（深度からワールド座標を戻す）
    float3 gViewPosition;        // カメラの位置
    uint gWidth;                 // 画面の幅
    uint gHeight;                // 画面の高さ
    uint gSampleScale;           // くじの画素 1 つが受け持つ画面の画素の 1 辺（1 か 2）
    uint2 gSampleSize;           // くじの画素の数（横・縦）
    uint gSampleCount;           // くじの画素 1 つが選ぶライトの数
    uint gFrameIndex;            // 乱数の列の番号
    uint gWhiteNoise;            // 1 = 画素とフレームで関わりの無い乱数を使う（ざらつき取りを DLSS に任せるとき）
    uint gTileCountX;            // 横に並ぶ升の数
    uint gHitInstanceTableIndex; // 材質のインスタンス表（アルファで抜ける所を調べる）
    uint gHitSubMeshTableIndex;  // 材質のサブメッシュ表
    float gShadowBias;           // レイの始点を面から離す距離の下限 [m]
    float gMaxRayDistance;       // 影のレイの長さの上限 [m]
    float2 gProjectionZW;        // 深度をカメラからの奥行きへ直す値（proj._33, proj._43）
    uint gAccumulatedFrames;     // 重ね終えたフレームの数（お手本の表示）
    float gPad0_;
};

/// @brief 升の 1 辺 [くじの画素]
static const uint kManyLightsTileSize = 8u;
/// @brief 影のレイの 1 グループが受け持つ本数
static const uint kManyLightsRaysPerGroup = 64u;
/// @brief 起動するグループを横に並べる数
static const uint kManyLightsGroupsPerRow = 1024u;
/// @brief くじの画素 1 つが選べるライトの数の上限
static const uint kManyLightsMaxSamples = 8u;
/// @brief 乱数の列を 1 フレームごとに進める数
static const uint kManyLightsNoiseFrameStride = 288u;

// 乱数の使い道ごとの、列の番号の印
static const uint kManyLightsSelectSequence = 0x9e3779b9u;
static const uint kManyLightsShadeSequence = 0x85ebca6bu;
static const uint kManyLightsRaySequence = 0xc2b2ae35u;

/// @brief くじで選んだライト 1 灯
struct LightSample
{
    uint listIndex;   // 画面用の格子のライトの列の添字
    uint pixelOffset; // くじの画素が代表に選んだ画面の画素（受け持つ画素の中の番号）
    bool valid;       // 選んだか
    bool visible;     // 光が届いたか
    float weight;     // 照らした明るさに掛ける値（選ばれやすさの逆数）
};

uint PackLightSample(LightSample sample)
{
    return (sample.listIndex & 1023u) | ((sample.pixelOffset & 3u) << 10u)
        | (sample.valid ? 1u << 12u : 0u) | (sample.visible ? 1u << 13u : 0u)
        | (f32tof16(min(sample.weight, 65504.0f)) << 16u);
}

/// @brief PackLightSample が光の届いた印を置く所
static const uint kLightSampleVisibleBit = 1u << 13u;

LightSample UnpackLightSample(uint packed)
{
    LightSample sample;
    sample.listIndex = packed & 1023u;
    sample.pixelOffset = (packed >> 10u) & 3u;
    sample.valid = (packed & (1u << 12u)) != 0u;
    sample.visible = (packed & kLightSampleVisibleBit) != 0u;
    sample.weight = f16tof32(packed >> 16u);
    return sample;
}

/// @brief くじの画素の、選んだライトの並びの先頭の番号
uint LightSampleOffset(uint2 samplePixel)
{
    return (samplePixel.y * gSampleSize.x + samplePixel.x) * gSampleCount;
}

/// @brief 影のレイの一覧の 1 本（くじの画素と、何本目か）
uint PackShadowRay(uint2 samplePixel, uint sampleIndex)
{
    return samplePixel.x | (samplePixel.y << 13u) | (sampleIndex << 26u);
}

void UnpackShadowRay(uint packed, out uint2 samplePixel, out uint sampleIndex)
{
    samplePixel = uint2(packed & 8191u, (packed >> 13u) & 8191u);
    sampleIndex = packed >> 26u;
}

/// @brief 升の位置を 1 つの値に詰める
uint PackTile(uint2 tile)
{
    return tile.x | (tile.y << 16u);
}

uint2 UnpackTile(uint packed)
{
    return uint2(packed & 0xffffu, packed >> 16u);
}

/// @brief くじの画素が受け持つ画面の画素のうち、番号 offset の画素
uint2 SampleToScreenPixel(uint2 samplePixel, uint offset)
{
    return gSampleScale == 1u ? samplePixel : samplePixel * 2u + uint2(offset & 1u, offset >> 1u);
}

/// @brief くじの画素が、このフレームに最初に見る画面の画素の番号（4 フレームで一巡し、となりとは違う所から始める）
uint FirstSampleOffset(uint2 samplePixel)
{
    static const uint kOrder[4] = { 0u, 3u, 1u, 2u };
    return gSampleScale == 1u ? 0u : kOrder[(gFrameIndex + samplePixel.x + 2u * samplePixel.y) & 3u];
}

/// @brief 画素ごと・フレームごとに散らした [0,1) の乱数 2 つ
/// @param sequence 使い道ごとの印（kManyLights*Sequence）
float2 ManyLightsNoise(uint2 pixel, uint sequence)
{
    const uint2 fixedPoint = gWhiteNoise != 0
        ? WhiteNoiseFixed(pixel, gFrameIndex ^ sequence)
        : R2SequenceFixed(HilbertIndex64(pixel) + kManyLightsNoiseFrameStride * (gFrameIndex & 63u) + (sequence & 0xffffu));
    return float2(UintToUnitFloat(fixedPoint.x), UintToUnitFloat(fixedPoint.y));
}

/// @brief 画面の画素の中心の NDC
float2 ManyLightsPixelToNDC(uint2 pixel)
{
    return ScreenUVToNDC((float2(pixel) + 0.5f) / float2(gWidth, gHeight));
}

#endif // MANY_LIGHTS_COMMON_HLSLI
