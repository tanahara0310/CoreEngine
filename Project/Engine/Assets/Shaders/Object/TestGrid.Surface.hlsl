// 機能テストの床と壁。ワールドの 1m・5m ごとの線と、メートルの数字を描く
#include "ModelSurface.hlsli"

struct Params
{
    float4 baseColor; ///< 面の色（リニア）
    float4 lineColor; ///< 線と数字の色（リニア）
    float4 horizonColor; ///< 遠くで溶ける先の色（リニア。カメラの背景色と同じ色にする）
    float checker; ///< 1m のマスの濃淡の差（0〜1）
    float ambient; ///< 影の中に残す明るさ（面の色に掛けて光らせる）
    float fadeStart; ///< 溶け始める距離（m）
    float fadeEnd; ///< horizonColor だけになる距離（m）
    float labels; ///< 1 = 数字を描く・0 = 描かない
    float lineStrength; ///< 1m の線の濃さ（0〜1）
    float fineStrength; ///< 0.1m の線の濃さ（0〜1）
};
ConstantBuffer<Params> gParams : register(b10);
Texture2D<float4> gDigits : register(t11); ///< 横 16 マスの字（0〜9・-・m・X・Z）

static const int kDigitColumns = 16;
static const int kMinus = 10;
static const int kMeter = 11;
static const int kAxisX = 12;
static const int kAxisZ = 13;
static const int kNoGlyph = -1;
static const int kMaxGlyphs = 6;

/// @brief 等間隔の格子の線の濃さ（0〜1）
/// @param footprint 1 画素が覆う長さ（m）
/// @note 1 画素より細い線は、太さを 1 画素にして、その分だけ薄くする。
float GridLines(float2 position, float2 footprint, float spacing, float width)
{
    float2 pixel = max(footprint / spacing, 1e-6f);
    float2 target = (width / spacing).xx;
    float2 drawn = clamp(target, pixel, 0.5f);
    float2 softness = pixel * 1.2f;
    float2 toLine = abs(frac(position / spacing + 0.5f) - 0.5f) * 2.0f;
    float2 coverage = 1.0f - smoothstep(drawn - softness, drawn + softness, toLine);
    coverage *= saturate(target / drawn);
    coverage = lerp(coverage, target, saturate(pixel * 2.0f - 1.0f));
    return lerp(coverage.x, 1.0f, coverage.y);
}

/// @brief 0 を通る線の濃さ（0〜1）
float AxisLine(float position, float footprint, float width)
{
    float drawn = max(width * 0.5f, footprint);
    float coverage = 1.0f - smoothstep(drawn - footprint, drawn + footprint, abs(position));
    return coverage * saturate(width * 0.5f / drawn);
}

/// @brief 左下を原点にして「[軸の字][-]数[m]」を書いたときの濃さ（0〜1）
/// @param local 字の左下からの位置（m）
/// @param height 字の高さ（m）
/// @param axis 先頭に付ける軸の字（付けないなら kNoGlyph）
/// @param dx,dy 画面の横と縦へ 1 画素進んだときの位置の変化（m）
float Number(float2 local, float height, int axis, int value, bool meter, float2 dx, float2 dy)
{
    const float2 glyphSize = float2(height * 0.5f, height);
    const float2 cell = local / glyphSize;
    if (any(cell < 0.0f) || cell.y >= 1.0f || cell.x >= kMaxGlyphs)
    {
        return 0.0f;
    }

    int glyphs[kMaxGlyphs] = { kNoGlyph, kNoGlyph, kNoGlyph, kNoGlyph, kNoGlyph, kNoGlyph };
    int count = 0;
    if (axis != kNoGlyph)
    {
        glyphs[count++] = axis;
    }
    if (value < 0)
    {
        glyphs[count++] = kMinus;
    }
    const uint digits = (uint)abs(value);
    if (digits >= 100)
    {
        glyphs[count++] = (int)((digits / 100) % 10);
    }
    if (digits >= 10)
    {
        glyphs[count++] = (int)((digits / 10) % 10);
    }
    glyphs[count++] = (int)(digits % 10);
    if (meter && count < kMaxGlyphs)
    {
        glyphs[count++] = kMeter;
    }

    const int glyph = glyphs[(int)cell.x];
    if (glyph == kNoGlyph)
    {
        return 0.0f;
    }
    const float2 uv = float2((glyph + frac(cell.x)) / kDigitColumns, 1.0f - cell.y);
    const float2 toUV = float2(1.0f / (glyphSize.x * kDigitColumns), -1.0f / glyphSize.y);
    return gDigits.SampleGrad(gClampSampler, uv, dx * toUV, dy * toUV).r;
}

/// @brief 床の数字の濃さ（X 軸と Z 軸に沿って 1m ごと・ほかは 5m の交点ごとに座標）
float FloorLabels(float2 position, float2 dx, float2 dy)
{
    const float2 cell = floor(position);
    const float2 local = position - cell;
    const int x = (int)cell.x;
    const int z = (int)cell.y;
    float mask = 0.0f;

    // X の目盛り（Z = 0 の線の手前）
    if (z == -1)
    {
        const float height = (x != 0 && x % 5 == 0) ? 0.44f : 0.30f;
        mask = max(mask, Number(float2(local.x - 0.06f, position.y + 0.07f + height), height, kNoGlyph, x, true, dx, dy));
    }
    // Z の目盛り（X = 0 の線の右）
    if (x == 0 && z != 0)
    {
        const float height = (z % 5 == 0) ? 0.44f : 0.30f;
        mask = max(mask, Number(local - float2(0.08f, 0.07f), height, kNoGlyph, z, true, dx, dy));
    }
    // 5m の交点の座標（軸の上は除く）
    const float2 major = floor(position / 5.0f) * 5.0f;
    if (major.x != 0.0f && major.y != 0.0f)
    {
        const float2 fromMajor = position - major;
        mask = max(mask, Number(fromMajor - float2(0.10f, 0.58f), 0.46f, kAxisX, (int)major.x, false, dx, dy));
        mask = max(mask, Number(fromMajor - float2(0.10f, 0.09f), 0.46f, kAxisZ, (int)major.y, false, dx, dy));
    }
    return mask;
}

/// @brief 壁の数字の濃さ（横 5m おきに、高さを 1m ごと）
float WallLabels(float2 position, float2 dx, float2 dy)
{
    const float y = floor(position.y);
    if (y < 1.0f)
    {
        return 0.0f;
    }
    const float2 local = float2(position.x - floor(position.x / 5.0f) * 5.0f, position.y - y);
    return Number(local - float2(0.08f, 0.07f), 0.36f, kNoGlyph, (int)y, true, dx, dy);
}

void Surface(SurfaceInput IN, inout SurfaceOutput OUT)
{
    // 面の向きでいちばん近い軸の平面へ写す（壁は正面から見て右が + になる向き）
    const float3 normal = normalize(IN.normalWS);
    const float3 facing = abs(normal);
    const bool isFloor = facing.y >= 0.5f;
    float2 position = IN.positionWS.xz;
    if (!isFloor)
    {
        const float right = (facing.z >= facing.x)
            ? (normal.z < 0.0f ? IN.positionWS.x : -IN.positionWS.x)
            : (normal.x > 0.0f ? IN.positionWS.z : -IN.positionWS.z);
        position = float2(right, IN.positionWS.y);
    }
    const float2 dx = ddx(position) * SurfaceTextureGradientScale();
    const float2 dy = ddy(position) * SurfaceTextureGradientScale();
    const float2 footprint = sqrt(dx * dx + dy * dy);
    const float coarsest = max(footprint.x, footprint.y);
    const float distanceToCamera = length(gCamera.worldPosition - IN.positionWS);

    // 1m のマスの濃淡（1 マスが数画素より小さい所は平均の濃さ）
    const float2 cell = floor(position);
    const float odd = fmod(abs(cell.x + cell.y), 2.0f);
    const float shade = lerp(odd, 0.5f, saturate(coarsest * 2.5f));
    float3 color = gParams.baseColor.rgb * (1.0f - gParams.checker * shade);

    // 線（0.1m は近くだけ・床は軸の線を太くする）
    float mask = GridLines(position, footprint, 0.1f, 0.005f) * gParams.fineStrength
        * (1.0f - smoothstep(5.0f, 13.0f, distanceToCamera));
    mask = max(mask, GridLines(position, footprint, 1.0f, 0.024f) * gParams.lineStrength);
    mask = max(mask, GridLines(position, footprint, 5.0f, 0.060f));
    if (isFloor)
    {
        mask = max(mask, max(AxisLine(position.x, footprint.x, 0.10f), AxisLine(position.y, footprint.y, 0.10f)));
    }

    // 数字（つぶれて読めない大きさでは消す。下向きの面には描かない）
    if (gParams.labels > 0.5f && !(isFloor && normal.y < 0.0f))
    {
        const float readable = 1.0f - smoothstep(0.035f, 0.060f, coarsest);
        mask = max(mask, (isFloor ? FloorLabels(position, dx, dy) : WallLabels(position, dx, dy)) * readable);
    }
    color = lerp(color, gParams.lineColor.rgb, saturate(mask));

    // 遠くは horizonColor だけにする（ベースカラー 0・金属感 1 でライトの影響を消す）
    const float fade = smoothstep(gParams.fadeStart, gParams.fadeEnd, distanceToCamera);
    OUT.baseColor = color * (1.0f - fade);
    OUT.alpha = 1.0f;
    OUT.metallic = fade;
    OUT.roughness = 0.95f;
    OUT.occlusion = 1.0f;
    OUT.emission = lerp(color * gParams.ambient, gParams.horizonColor.rgb, fade);
}
