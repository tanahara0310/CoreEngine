#ifndef RAIN_MATERIAL_HLSLI
#define RAIN_MATERIAL_HLSLI

// ============================================================
// 雨で濡れた面の材質を求める関数
// ============================================================

/// @brief 水がしみ込み始める粗さと、いちばんしみ込む粗さ
static const float2 kPorousRoughness = float2(0.5f, 0.9f);
/// @brief 上を向いた面を 1 としたときの、垂直な壁の濡れ具合
static const float kWallWetness = 0.5f;
/// @brief 下を向いた面を濡らさない（面の向きの y が左でそのまま、右で 0）
static const float2 kDownwardNormalY = float2(-0.05f, -0.25f);

/// @brief 水のしみ込みやすさ [0,1]。ざらざらした面ほど大きく、金属は 0
float SurfacePorosity(float roughness, float metallic)
{
    return saturate((roughness - kPorousRoughness.x) / (kPorousRoughness.y - kPorousRoughness.x))
        * (1.0f - saturate(metallic));
}

/// @brief 面の向きで決まる、雨の受けやすさ [0,1]
/// @param faceNormalY 凹凸を含まない面の向きの y（1 = 真上・0 = 壁・-1 = 真下）
/// @param shadingNormalY 凹凸を含む法線の y
float RainCatch(float faceNormalY, float shadingNormalY)
{
    const float notDownward =
        saturate((faceNormalY - kDownwardNormalY.y) / (kDownwardNormalY.x - kDownwardNormalY.y));
    return notDownward * lerp(kWallWetness, 1.0f, saturate(shadingNormalY));
}

/// @brief 濡れた面の色に掛ける倍率
/// @param albedoScale いちばんしみ込む面が濡れきったときの倍率
float WetAlbedoFactor(float roughness, float metallic, float wetness, float albedoScale)
{
    return lerp(1.0f, albedoScale, wetness * SurfacePorosity(roughness, metallic));
}

/// @brief 濡れた面の粗さ
/// @param wetRoughness 濡れきった面の粗さの上限
float WetRoughness(float roughness, float wetness, float wetRoughness)
{
    return lerp(roughness, min(roughness, wetRoughness), wetness);
}

#endif // RAIN_MATERIAL_HLSLI
