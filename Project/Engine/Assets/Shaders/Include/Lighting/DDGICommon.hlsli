#ifndef DDGI_COMMON_HLSLI
#define DDGI_COMMON_HLSLI

// ============================================================
// 動く光の照り返し（DDGI）の共通の定義
// 光を測る点を段ごとに格子に並べ、点ごとに照り返しと距離を小さな正方形の画像に畳んで持つ。
// 画像は全部の点を 1 枚に並べたもの（列 = x + y × 横の数・行 = z + 段 × 奥行きの数）。
// ============================================================

#include "../Common/Octahedral.hlsli"
#include "../Common/ColorSpace.hlsli"

/// @brief 段の数の上限
static const uint kDDGIMaxCascades = 3;
/// @brief 1 点の照り返しの画素の数（縁の 1 画素を含む一辺）
static const uint kDDGIIrradianceTexels = 8;
/// @brief 1 点の距離の画素の数（縁の 1 画素を含む一辺）
static const uint kDDGIDistanceTexels = 16;
/// @brief 照り返しを縮めて持つ乗数（書くときに 1/γ 乗・読むときに γ 乗）
static const float kDDGIIrradianceGamma = 5.0f;
/// @brief 1 点のレイの本数の上限
static const uint kDDGIMaxRaysPerProbe = 256;
/// @brief 距離を測る範囲（点の格子の対角線に対する倍率）
static const float kDDGIDistanceRangeScale = 1.5f;
/// @brief 距離を混ぜるときの向きの重みの鋭さ（重み = cos の何乗か。レイの向きに近い画素ほど強く効かせる）
static const float kDDGIDistanceSharpness = 50.0f;
/// @brief 距離を混ぜるレイの向きの下限（cos。これ以下のレイは足さない）
static const float kDDGIDistanceWeightCutoff = 0.8f;
/// @brief 距離の画像の 1 画素に効くレイの表の長さの上限
static const uint kDDGIDistanceWeightEntries = 48;
/// @brief 点の置き場所と使うかどうかを決めるレイの本数（向きは回さない）
static const uint kDDGIStateRayCount = 32;
/// @brief 点を格子からずらせる量の上限（点の間隔に対する割合）
static const float kDDGIMaxProbeOffset = 0.45f;
/// @brief 点の状態の w：まわりの格子の箱の中に面が無い点（使わない）
static const float kDDGIProbeStateEmpty = -1.0f;
/// @brief 点の状態の w：物に埋まった点（使わない）
static const float kDDGIProbeStateBuried = -2.0f;

/// @brief 点の入れ物（C++ の DDGIVolumeGpu と同じ並び）
struct DDGIVolume
{
    float4 cascadeOriginSpacing[kDDGIMaxCascades]; // xyz = 格子 (0,0,0) の位置 / w = 点の間隔 [m]
    float4 cascadeScroll[kDDGIMaxCascades];        // xyz = 格子の巡回のずれ（整数） / w = 未使用
    uint probeCountX;                              // 1 段の点の数（横）
    uint probeCountY;                              // 1 段の点の数（高さ）
    uint probeCountZ;                              // 1 段の点の数（奥行き）
    uint cascadeCount;                             // 段の数（0 = 点が無い）
    float2 irradianceTexelSize;                    // 1 / 照り返しの画像の大きさ
    float2 distanceTexelSize;                      // 1 / 距離の画像の大きさ
    float normalBias;                              // 読む位置を法線へずらす量（点の間隔に対する割合）
    float viewBias;                                // 読む位置を視点へずらす量（点の間隔に対する割合）
    float intensity;                               // 照り返しの強さ
    uint raysPerProbe;                             // 1 点のレイの本数
};

/// @brief 1 段の点の数
uint3 DDGIProbeCounts(DDGIVolume volume)
{
    return uint3(volume.probeCountX, volume.probeCountY, volume.probeCountZ);
}

/// @brief 1 段の点の数の合計
uint DDGIProbesPerCascade(DDGIVolume volume)
{
    return volume.probeCountX * volume.probeCountY * volume.probeCountZ;
}

/// @brief 全段の点の数の合計
uint DDGITotalProbeCount(DDGIVolume volume)
{
    return DDGIProbesPerCascade(volume) * volume.cascadeCount;
}

/// @brief 正の剰余（負の数も 0 〜 n-1 へ）
int3 DDGIPositiveMod(int3 value, int3 n)
{
    return ((value % n) + n) % n;
}

/// @brief 格子の座標 → 画像の上の置き場の座標（巡回のずれを足す）
uint3 DDGIStorageFromGrid(DDGIVolume volume, uint cascade, int3 grid)
{
    const int3 counts = int3(DDGIProbeCounts(volume));
    return uint3(DDGIPositiveMod(grid + int3(volume.cascadeScroll[cascade].xyz), counts));
}

/// @brief 画像の上の置き場の座標 → 格子の座標（巡回のずれを引く）
int3 DDGIGridFromStorage(DDGIVolume volume, uint cascade, uint3 storage)
{
    const int3 counts = int3(DDGIProbeCounts(volume));
    return DDGIPositiveMod(int3(storage) - int3(volume.cascadeScroll[cascade].xyz), counts);
}

/// @brief 置き場の座標 → 画像の上の点の列と行
uint2 DDGIProbeAtlasCoord(DDGIVolume volume, uint cascade, uint3 storage)
{
    return uint2(storage.x + storage.y * volume.probeCountX, storage.z + cascade * volume.probeCountZ);
}

/// @brief 段の中の点の番号 → 置き場の座標
uint3 DDGIStorageFromLocalIndex(DDGIVolume volume, uint local)
{
    uint3 storage;
    storage.x = local % volume.probeCountX;
    local /= volume.probeCountX;
    storage.y = local % volume.probeCountY;
    storage.z = local / volume.probeCountY;
    return storage;
}

/// @brief 点の通し番号 → 段と置き場の座標
void DDGIProbeFromIndex(DDGIVolume volume, uint probeIndex, out uint cascade, out uint3 storage)
{
    const uint perCascade = DDGIProbesPerCascade(volume);
    cascade = probeIndex / perCascade;
    storage = DDGIStorageFromLocalIndex(volume, probeIndex - cascade * perCascade);
}

/// @brief 格子の点の位置（ずらす前）
float3 DDGIGridPosition(DDGIVolume volume, uint cascade, int3 grid)
{
    const float4 originSpacing = volume.cascadeOriginSpacing[cascade];
    return originSpacing.xyz + float3(grid) * originSpacing.w;
}

/// @brief 縮めた照り返しを半分だけ戻す（kDDGIIrradianceGamma の半分の 2.5 乗 = 2 乗 × 平方根）
float3 DDGIHalfDecodeIrradiance(float3 encoded)
{
    const float3 value = max(encoded, 0.0f);
    return value * value * sqrt(value);
}

/// @brief 点の状態（xyz = 格子からずらした量 [m] / w = 測り直した回数。負なら使わない点）
float4 DDGILoadProbeData(Texture2D<float4> probeData, uint2 atlasCoord)
{
    return probeData.Load(int3(atlasCoord, 0));
}

/// @brief 点を使うか（測り直す・混ぜる）
bool DDGIProbeIsActive(float4 data)
{
    return data.w >= 0.0f;
}

/// @brief 点の値を読めるか（使う点で、1 回以上測った）
bool DDGIProbeIsReadable(float4 data)
{
    return data.w >= 1.0f;
}

/// @brief 距離を測る範囲 [m]（これより遠い当たりは同じ距離として数える）
float DDGIDistanceRange(DDGIVolume volume, uint cascade)
{
    return volume.cascadeOriginSpacing[cascade].w * sqrt(3.0f) * kDDGIDistanceRangeScale;
}

/// @brief 球の上にほぼ均等に並ぶ向き（球面フィボナッチ）
float3 DDGISphericalFibonacci(uint index, uint count)
{
    const float kGoldenFraction = 0.61803398875f;
    const float phi = 6.28318530718f * frac(float(index) * kGoldenFraction);
    const float cosTheta = 1.0f - (2.0f * float(index) + 1.0f) / float(count);
    const float sinTheta = sqrt(saturate(1.0f - cosTheta * cosTheta));
    return float3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);
}

/// @brief 点から撃つ index 本目のレイの向き（毎回 rotation で全体を回す）
float3 DDGIRayDirection(uint index, uint count, float4x4 rotation)
{
    return normalize(mul(float4(DDGISphericalFibonacci(index, count), 0.0f), rotation).xyz);
}

/// @brief 正方形の 1 点の画像の中の画素（縁を除く）の中心 → 向き
/// @param texel    1 点の画像の中の画素の座標（1 〜 texels-2）
/// @param texels   1 点の画像の一辺（縁を含む）
float3 DDGITexelDirection(uint2 texel, uint texels)
{
    const float interior = float(texels - 2);
    const float2 uv = ((float2(texel) - 0.5f) / interior) * 2.0f - 1.0f;
    return OctahedralDecode(uv);
}

/// @brief 向き → 1 点の画像の中の位置（画素の単位。縁を除いた内側に写す）
/// @param texels 1 点の画像の一辺（縁を含む）
float2 DDGIOctahedralTexel(float3 direction, uint texels)
{
    const float interior = float(texels - 2);
    return (OctahedralEncode(direction) * 0.5f + 0.5f) * interior + 1.0f;
}

/// @brief 点の列と行と、1 点の画像の中の位置 → 画像の UV
/// @param atlasCoord 点の列と行
/// @param texel      1 点の画像の中の位置（DDGIOctahedralTexel）
/// @param texels     1 点の画像の一辺（縁を含む）
/// @param texelSize  1 / 画像の大きさ
float2 DDGIAtlasUVFromTexel(uint2 atlasCoord, float2 texel, uint texels, float2 texelSize)
{
    return (float2(atlasCoord * texels) + texel) * texelSize;
}

/// @brief 向き → 画像の UV（縁を除いた内側に写す）
/// @param atlasCoord 点の列と行
/// @param texels     1 点の画像の一辺（縁を含む）
/// @param texelSize  1 / 画像の大きさ
float2 DDGIAtlasUV(uint2 atlasCoord, float3 direction, uint texels, float2 texelSize)
{
    return DDGIAtlasUVFromTexel(atlasCoord, DDGIOctahedralTexel(direction, texels), texels, texelSize);
}

/// @brief 縁の画素が写す内側の画素（八面体の折り返しに合わせる）
/// @param texel  1 点の画像の中の画素の座標（縁）
/// @param texels 1 点の画像の一辺（縁を含む）
uint2 DDGIBorderSource(uint2 texel, uint texels)
{
    const uint last = texels - 1;
    const bool left = (texel.x == 0);
    const bool right = (texel.x == last);
    const bool top = (texel.y == 0);
    const bool bottom = (texel.y == last);
    if ((left || right) && (top || bottom))
    {
        // 角は向かいの角の内側
        return uint2(left ? texels - 2 : 1, top ? texels - 2 : 1);
    }
    if (top || bottom)
    {
        return uint2(last - texel.x, top ? 1 : texels - 2);
    }
    return uint2(left ? 1 : texels - 2, last - texel.y);
}

/// @brief 空の光の拡散を、読んだ照り返しと混ぜる
/// @param skyIrradiance 空の光の拡散（放射照度 / π・サーフェス光単位）
/// @param ddgi          読んだ照り返し（rgb = 強さを掛ける前 / a = 使う割合）
/// @param intensity     照り返しの強さ
float3 DDGIBlendSkyIrradiance(float3 skyIrradiance, float4 ddgi, float intensity)
{
    return lerp(skyIrradiance, ddgi.rgb * intensity, ddgi.a);
}

/// @brief 空の映り込みに掛ける割合（混ぜた拡散が空の光の拡散より暗くなった割合。明るくはしない）
/// @param blendedIrradiance DDGIBlendSkyIrradiance で混ぜた拡散
/// @param skyIrradiance     空の光の拡散
float DDGISkySpecularOcclusion(float3 blendedIrradiance, float3 skyIrradiance)
{
    const float sky = Luminance(skyIrradiance);
    return (sky > 1.0e-6f) ? saturate(Luminance(blendedIrradiance) / sky) : 1.0f;
}

#endif // DDGI_COMMON_HLSLI
