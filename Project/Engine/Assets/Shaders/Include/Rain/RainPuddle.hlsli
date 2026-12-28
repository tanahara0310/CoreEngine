#ifndef RAIN_PUDDLE_HLSLI
#define RAIN_PUDDLE_HLSLI

// ============================================================
// 水たまりができる所を、ワールドの位置で決まる模様と、地面の形から求める関数
// ------------------------------------------------------------
// 【include する側の決まり】次の 2 つを宣言し、RainExposure.hlsli の後で include すること。
//   Texture2D<float2> gRainGround                … 地面の形（RainMapStore.CS.hlsl が書く）
//   StructuredBuffer<PuddleVolume> gPuddleVolumes … 水たまりの範囲（この構造体は RainPuddleVolume.hlsli）
// ============================================================

/// @brief くぼみ 1m あたり、模様の値をどれだけ下げるか
static const float kPuddleBasinWeight = 1.7f;
/// @brief 模様に効かせるくぼみの範囲 [m]（高い所・低い所）
static const float2 kPuddleBasinRange = float2(-0.06f, 0.08f);
/// @brief 水たまりの縁の、模様の値の幅（外・内）
static const float2 kPuddleEdge = float2(-0.008f, 0.026f);
/// @brief 水たまりのまわりの湿った所の、模様の値の幅（外・内）
static const float2 kPuddleDampEdge = float2(-0.10f, -0.012f);
/// @brief 画素の面と地図の面が同じ面と見なせる高さの差 [m]
static const float kPuddleSameSurfaceHeight = 0.1f;
/// @brief 水たまりの範囲の端で、量をなめらかに変える幅 [m]
static const float kPuddleVolumeFade = 0.5f;

/// @brief 地面の形
struct RainGround
{
    float basin; // くぼみの深さ [m]（低い所ほど大きい。まわりより高い所は負）
    float hold;  // 水のとどまりやすさ [0,1]（坂や台の上では 0）
};

/// @brief 水のとどまりやすさのうち、傾きで決まる分
/// @param slope 傾き（tan）
float SlopeHold(float slope)
{
    return 1.0f - smoothstep(kRainFlatSlope.x, kRainFlatSlope.y, slope);
}

/// @brief 格子点の乱数 [0,1)
float RainCellRandom(int2 cell, uint seed)
{
    uint value = (uint)cell.x * 0x8da6b343u ^ (uint)cell.y * 0xd8163841u ^ seed * 0xcb1ab31fu;
    value = (value ^ (value >> 16)) * 0x7feb352du;
    value = (value ^ (value >> 15)) * 0x846ca68bu;
    value ^= value >> 16;
    return (float)(value >> 8) / 16777216.0f;
}

/// @brief 格子点の乱数をなめらかにつないだ模様 [0,1)
float RainValueNoise(float2 position, uint seed)
{
    const int2 cell = (int2)floor(position);
    const float2 t = position - floor(position);
    const float2 f = t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
    const float low = lerp(RainCellRandom(cell, seed), RainCellRandom(cell + int2(1, 0), seed), f.x);
    const float high = lerp(RainCellRandom(cell + int2(0, 1), seed), RainCellRandom(cell + int2(1, 1), seed), f.x);
    return lerp(low, high, f.y);
}

/// @brief 格子点の向きと、そこからの位置の内積
float RainCellGradient(int2 cell, float2 offset, uint seed)
{
    float2 direction;
    sincos(6.2831853f * RainCellRandom(cell, seed), direction.y, direction.x);
    return dot(direction, offset);
}

/// @brief 格子の癖が出にくい、丸みのある模様（0.5 を真ん中に 0〜1 くらい）
float RainGradientNoise(float2 position, uint seed)
{
    const int2 cell = (int2)floor(position);
    const float2 t = position - floor(position);
    const float2 f = t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
    const float low = lerp(RainCellGradient(cell, t, seed),
        RainCellGradient(cell + int2(1, 0), t - float2(1.0f, 0.0f), seed), f.x);
    const float high = lerp(RainCellGradient(cell + int2(0, 1), t - float2(0.0f, 1.0f), seed),
        RainCellGradient(cell + int2(1, 1), t - float2(1.0f, 1.0f), seed), f.x);
    return 0.5f + 0.75f * lerp(low, high, f.y);
}

/// @brief 水たまりのできにくさ（値が小さい所から水がたまる）
/// @param size 水たまりの大きさの目安 [m]
float PuddleField(float2 worldXZ, float basin, float size)
{
    // 細かさごとに向きを回して重ねる。いちばん大きい模様で、集まる所とまばらな所を作る
    const float2 position = worldXZ * (0.8f / size);
    const float pattern = 0.22f * RainGradientNoise(mul(float2x2(-0.801f, -0.598f, 0.598f, -0.801f), position) * 0.31f, 14)
        + 0.52f * RainGradientNoise(mul(float2x2(0.825f, -0.565f, 0.565f, 0.825f), position), 11)
        + 0.21f * RainGradientNoise(mul(float2x2(-0.323f, -0.946f, 0.946f, -0.323f), position) * 2.7f, 12)
        + 0.05f * RainValueNoise(mul(float2x2(-0.999f, -0.042f, 0.042f, -0.999f), position) * 8.3f, 13);
    return pattern - kPuddleBasinWeight * clamp(basin, kPuddleBasinRange.x, kPuddleBasinRange.y);
}

/// @brief 平らな地面の share（0〜1）の広さが水たまりになる、水のたまる高さ
/// @details PuddleField の模様の値の分布を近似した式。0 に近いときは、くぼみにも水が残らない高さまで下げる
float PuddleLevel(float share)
{
    const float x = 2.0f * saturate(share) - 1.0f;
    const float x2 = x * x;
    return 0.5f + x * (0.13f + 0.0766f * x2 * x2) - 0.6f * saturate(1.0f - share / 0.05f);
}

/// @brief 水たまりの濃さ [0,1]
/// @param softness 縁を広げる幅（遠くで縁がちらつかないように、画素の大きさに合わせる）
float PuddleCoverage(float field, float level, float softness)
{
    return smoothstep(kPuddleEdge.x - softness, kPuddleEdge.y + softness, level - field);
}

/// @brief 水たまりのまわりの湿り [0,1]
float PuddleDampness(float field, float level)
{
    return smoothstep(kPuddleDampEdge.x, kPuddleDampEdge.y, level - field);
}

/// @brief 画素と同じ面のテクセルだけを混ぜて、地面の形を読む
/// @param slopeHold 画素の面の傾きで決まる、水のとどまりやすさ（坂の端では、地図の値より小さくなる）
RainGround SampleRainGround(float3 worldPos, float slopeHold)
{
    const float2 column = RainColumn(worldPos);
    const float inside = RainMapInside(column);
    RainGround ground;
    ground.basin = 0.0f;
    ground.hold = slopeHold;
    if (inside <= 0.0f)
    {
        return ground;
    }
    const float2 position = column * kRainMapTexelsPerMeter - 0.5f;
    const float2 base = floor(position);
    const float2 f = position - base;
    // 4 テクセルの角を引く（返る並びは (0,1)・(1,1)・(1,0)・(0,0)）
    const float2 corner = frac((base + 1.0f) / (float)kRainMapResolution);
    float4 weights = float4((1.0f - f.x) * f.y, f.x * f.y, f.x * (1.0f - f.y), (1.0f - f.x) * (1.0f - f.y));
    weights *= step(abs(gRainMap.GatherRed(gRainMapSampler, corner) - worldPos.y), kPuddleSameSurfaceHeight.xxxx);
    const float total = dot(weights, 1.0f);
    const float4 normalized = weights / max(total, 1.0e-4f);
    const float basin = dot(normalized, gRainGround.GatherRed(gRainMapSampler, corner)) * 2.0f - 1.0f;
    const float hold = dot(normalized, gRainGround.GatherGreen(gRainMapSampler, corner));
    ground.basin = basin * kRainGroundBasinScale * inside;
    ground.hold = lerp(slopeHold, total > 0.0f ? min(hold, slopeHold) : 0.0f, inside);
    return ground;
}

/// @brief 水たまりの範囲で変えた、水たまりの量の倍率
float PuddleVolumeScale(float3 worldPos, uint volumeCount)
{
    float scale = 1.0f;
    for (uint i = 0; i < volumeCount; ++i)
    {
        const PuddleVolume volume = gPuddleVolumes[i];
        const float3 offset = worldPos - volume.center;
        const float3 inner = volume.halfSize
            - abs(float3(dot(offset, volume.axisX), dot(offset, volume.axisY), dot(offset, volume.axisZ)));
        if (all(inner > 0.0f))
        {
            scale *= lerp(1.0f, volume.amount, saturate(min(inner.x, inner.z) / kPuddleVolumeFade));
        }
    }
    return scale;
}

#endif // RAIN_PUDDLE_HLSLI
