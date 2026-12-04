/// @file FFTOceanNormalDownsample.CS.hlsl
/// @brief FFT の海の法線の画像の 1 段粗いミップを、細かいミップの 2×2 から作る
/// @details xyz は 4 つの傾きの平均を法線に直して符号化したもの。
///          w は平均で消えた傾きの分散（x・z の傾きの二乗和）。細かいミップの w の平均に、
///          4 つの傾きの平均からのずれの二乗の平均を足す。ミップ 0 の w は 0

RWTexture2DArray<float4> gSourceMip : register(u0); // 入力: 1 段細かいミップ（全カスケード）
RWTexture2DArray<float4> gDestMip : register(u1);   // 出力: 作るミップ（全カスケード）

/// @brief 符号化した法線から傾き（法線の xz ÷ y）を返す
float2 DecodeSlope(float3 encodedNormal)
{
    const float3 n = normalize(encodedNormal * 2.0f - 1.0f);
    return n.xz / max(n.y, 1.0e-3f);
}

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID)
{
    uint width, height, slices;
    gDestMip.GetDimensions(width, height, slices);
    if (dtid.x >= width || dtid.y >= height || dtid.z >= slices)
    {
        return;
    }

    const uint2 source = dtid.xy * 2u;
    const uint2 offsets[4] = { uint2(0u, 0u), uint2(1u, 0u), uint2(0u, 1u), uint2(1u, 1u) };

    float2 slopes[4];
    float2 meanSlope = float2(0.0f, 0.0f);
    float variance = 0.0f;
    [unroll]
    for (uint i = 0; i < 4u; ++i)
    {
        const float4 texel = gSourceMip[uint3(source + offsets[i], dtid.z)];
        slopes[i] = DecodeSlope(texel.xyz);
        meanSlope += slopes[i];
        variance += texel.w;
    }
    meanSlope *= 0.25f;

    [unroll]
    for (uint j = 0; j < 4u; ++j)
    {
        const float2 d = slopes[j] - meanSlope;
        variance += dot(d, d);
    }
    variance *= 0.25f;

    const float3 meanNormal = normalize(float3(meanSlope.x, 1.0f, meanSlope.y));
    gDestMip[dtid] = float4(meanNormal * 0.5f + 0.5f, variance);
}
