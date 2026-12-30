/// @file Sampling.hlsli
/// @brief 準乱数列と重要度サンプリングの共通実装
/// @details Hammersley 点列と GGX 重要度サンプリングは IBL・大気プリフィルタ・SSAO で
///          まったく同じコードが複製されていた。ここに集約する。

#ifndef SAMPLING_HLSLI
#define SAMPLING_HLSLI

#include "ShaderMath.hlsli"

// ===================================================================
// 低不一致列（Hammersley）
// ===================================================================
/// @brief Van der Corput 列（基数2のビット反転）
float RadicalInverse_VdC(uint bits)
{
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float(bits) * 2.3283064365386963e-10f; // / 0x100000000
}

/// @brief Hammersley 点列の i 番目（全 N 点）を返す
float2 Hammersley(uint i, uint N)
{
    return float2(float(i) / float(N), RadicalInverse_VdC(i));
}

// ===================================================================
// 接空間の基底
// ===================================================================
/// @brief 法線から正規直交基底（接線・従法線）を構築する
/// @param N 単位法線
/// @param tangent 出力: N に直交する接線
/// @param bitangent 出力: N・tangent に直交する従法線
void BuildOrthonormalBasis(float3 N, out float3 tangent, out float3 bitangent)
{
    // N が Z 軸とほぼ平行なときは cross が退化するので基準軸を切り替える
    float3 up = abs(N.z) < 0.999f ? float3(0.0f, 0.0f, 1.0f) : float3(1.0f, 0.0f, 0.0f);
    tangent = normalize(cross(up, N));
    bitangent = cross(N, tangent);
}

// ===================================================================
// 重要度サンプリング
// ===================================================================
/// @brief GGX（Trowbridge-Reitz）分布に従うハーフベクトルをサンプリングする
/// @param Xi [0,1]^2 の一様乱数
/// @param N 法線ベクトル（ワールド空間）
/// @param roughness 粗さ [0,1]
/// @return ワールド空間のハーフベクトル
float3 ImportanceSampleGGX(float2 Xi, float3 N, float roughness)
{
    float a = roughness * roughness;

    // 球面座標での角度計算
    float phi = TWO_PI * Xi.x;
    float cosTheta = sqrt((1.0f - Xi.y) / (1.0f + (a * a - 1.0f) * Xi.y));
    float sinTheta = sqrt(1.0f - cosTheta * cosTheta);

    // 接空間でのハーフベクトル
    float3 H;
    H.x = cos(phi) * sinTheta;
    H.y = sin(phi) * sinTheta;
    H.z = cosTheta;

    // 接空間 → ワールド空間
    float3 tangent, bitangent;
    BuildOrthonormalBasis(N, tangent, bitangent);
    return normalize(tangent * H.x + bitangent * H.y + N * H.z);
}

/// @brief コサイン重み付き半球サンプリング（接空間・+Z が法線）
/// @param xi [0,1]^2 の一様乱数
float3 HemisphereSampleCosine(float2 xi)
{
    float phi = TWO_PI * xi.x;
    float cosTheta = sqrt(1.0f - xi.y);
    float sinTheta = sqrt(xi.y);
    return float3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);
}

/// @brief GGX の面が光を返す向きを、見えている微小面だけから選ぶ（bounded VNDF・接空間・+Z が法線）
/// @param V     面から見る側への向き（正規化済み・V.z > 0）
/// @param alpha 粗さの 2 乗
/// @param xi    [0,1]^2 の一様乱数
/// @return 反射した光の向き。選んだ向きの確率は「GGX の分布 D × V だけで決まる係数」になる
float3 SampleGGXBoundedVNDF(float3 V, float alpha, float2 xi)
{
    // 粗さで潰した空間では、見えている微小面の反射の向きが球の帽子の形に一様に並ぶ
    const float3 stretched = normalize(float3(V.xy * alpha, V.z));

    // 面の下へ向く分を除いた帽子の下の端
    const float alpha2 = alpha * alpha;
    const float s = 1.0f + length(V.xy);
    const float s2 = s * s;
    const float bound = (1.0f - alpha2) * s2 / (s2 + alpha2 * V.z * V.z) * stretched.z;

    const float phi = TWO_PI * xi.x;
    const float z = (1.0f - xi.y) * (1.0f + bound) - bound;
    const float sinTheta = sqrt(saturate(1.0f - z * z));
    const float3 cap = float3(sinTheta * cos(phi), sinTheta * sin(phi), z);

    // 微小面の向きへ戻して反射する
    const float3 halfVector = stretched + cap;
    const float3 H = normalize(float3(halfVector.xy * alpha, max(halfVector.z, 1.0e-6f)));
    return 2.0f * dot(V, H) * H - V;
}

// ===================================================================
// 整数の乱数と R2 列
// ===================================================================
/// @brief PCG ハッシュ
uint PcgHash(uint seed)
{
    uint state = seed * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

/// @brief 整数の乱数を [0,1) の一様な乱数にする
float UintToUnitFloat(uint value)
{
    return float(value >> 8u) * (1.0f / 16777216.0f);
}

/// @brief 画素とも列の番号とも関わりの無い 2 つの乱数（固定小数。2^32 で割ると 0～1）
/// @param sequence 列の番号。フレームや本数ごとに違う値を渡す
uint2 WhiteNoiseFixed(uint2 pixel, uint sequence)
{
    const uint h = PcgHash(pixel.x + PcgHash(pixel.y + PcgHash(sequence)));
    return uint2(h, PcgHash(h));
}

/// @brief 半精度（16 ビットの浮動小数点）で表せる上下 2 つの値のどちらかへ、近さに比べた確率で丸める
/// @details 何度も書き直すと、丸めた値の平均が元の値に一致する（書く側の丸め方に左右されない）。
///          random は [0,1) の一様な乱数。
float StochasticRoundToHalf(float value, float random)
{
    const float magnitude = abs(value);
    const float exponent = max(floor(log2(max(magnitude, 1.0e-30f))), -14.0f);
    const float step = exp2(exponent - 10.0f);
    return sign(value) * floor(magnitude / step + random) * step;
}

float2 StochasticRoundToHalf(float2 value, float random)
{
    return float2(StochasticRoundToHalf(value.x, random), StochasticRoundToHalf(value.y, random));
}

float3 StochasticRoundToHalf(float3 value, float random)
{
    return float3(StochasticRoundToHalf(value.x, random), StochasticRoundToHalf(value.y, random),
        StochasticRoundToHalf(value.z, random));
}

/// @brief R2（Roberts）低食い違い列の第 n 項を 32bit 固定小数で返す
/// @details 加算列 x_{n+1} = x_n + alpha (mod 1) を uint の桁あふれで求める。
///          alpha = round(2^32 / g), round(2^32 / g^2)（g = 塑性数 1.324717957…）。
///          整数のまま求めるので、n が大きくても列は崩れない。
/// @note 連続する n が 2 次元空間へ均等に散るので、1 画素 1 本でも時間方向に層化された列になる。
uint2 R2SequenceFixed(uint n)
{
    return uint2(n * 3242174889u, n * 2447445413u);
}

/// @brief 画素ごとの Cranley-Patterson 回転量
/// @details R2 列へ画素ごとのずらしを足し、空間方向は無相関・時間方向は層化された列にする。
uint2 SampleRotation(uint2 pixel)
{
    uint h = PcgHash(pixel.x * 73856093u ^ pixel.y * 19349663u);
    return uint2(h, PcgHash(h));
}

/// @brief 64x64 の升の中で、画素がヒルベルト曲線の何番目かを返す
/// @details 近くの画素は番号も近い。番号で R2 列を引くと、となり合う画素の乱数が互いに違う値へ散る。
uint HilbertIndex64(uint2 pixel)
{
    uint2 p = pixel & 63u;
    uint index = 0;
    [unroll]
    for (uint level = 32u; level > 0u; level >>= 1u)
    {
        const uint2 region = uint2((p.x & level) != 0u ? 1u : 0u, (p.y & level) != 0u ? 1u : 0u);
        index += level * level * ((3u * region.x) ^ region.y);
        if (region.y == 0u)
        {
            if (region.x == 1u)
            {
                p = 63u - p;
            }
            p = p.yx;
        }
    }
    return index;
}

/// @brief 乱数の列を 1 フレームごとに進める数
static const uint kNoiseFrameStride = 288u;

/// @brief 画素ごと・フレームごとに散らした [0,1) の乱数 2 つ（となりの画素とも、前後のフレームとも違う値になる）
/// @param sequence 使い道ごとの、列の番号の印
float2 SpatioTemporalNoise(uint2 pixel, uint frameIndex, uint sequence)
{
    const uint2 fixedPoint = R2SequenceFixed(
        HilbertIndex64(pixel) + kNoiseFrameStride * (frameIndex & 63u) + (sequence & 0xffffu));
    return float2(UintToUnitFloat(fixedPoint.x), UintToUnitFloat(fixedPoint.y));
}

#endif // SAMPLING_HLSLI
