#ifndef MANY_LIGHTS_TERMS_HLSLI
#define MANY_LIGHTS_TERMS_HLSLI

// ============================================================
// 大量のライトの照明の絵 2 枚の、面の色と反射の強さの割り方と掛け方
// （照らす側は割って書き、画面の合成は掛けて足す。両方が同じ式を使う）
// 【include する側の決まり】PBR.hlsli を先に取り込むこと
// ============================================================

/// @brief つやの絵を割る（掛ける）値。面が鏡のように返す光の割合に近い
float3 ManyLightsSpecularTint(float3 F0, float roughness, float NdotV)
{
    const float2 brdf = EnvBRDFApprox(roughness, NdotV);
    return max(F0 * brdf.x + brdf.y, 1.0e-3f);
}

/// @brief 2 枚の絵を、面の色と反射の強さを掛けて 1 つの明るさにする
float3 ComposeManyLights(float3 diffuse, float3 specular, float3 albedo, float metallic, float3 F0,
    float roughness, float NdotV)
{
    return diffuse * albedo * (1.0f - metallic) + specular * ManyLightsSpecularTint(F0, roughness, NdotV);
}

#endif // MANY_LIGHTS_TERMS_HLSLI
