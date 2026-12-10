// ============================================================
// 薄い面（葉・草）の透け
// G バッファの金属度の欄（EmissiveMetallic の a）に負の値を書いた画素を「透ける薄い面」とし、
// その大きさを透けの強さにする（葉は金属でないので、金属度と同時には使わない）。
// ============================================================
#ifndef TRANSLUCENCY_INCLUDED
#define TRANSLUCENCY_INCLUDED

static const float kTranslucencyInvPi = 0.31830989f;

/// @brief 金属度の欄へ書く値（透けがあれば負の値、無ければ金属度）
float EncodeMetallicTranslucency(float metallic, float translucency)
{
    return translucency > 0.0f ? -saturate(translucency) : saturate(metallic);
}

/// @brief 金属度の欄の値を、金属度と透けに分ける
void DecodeMetallicTranslucency(float value, out float metallic, out float translucency)
{
    metallic = saturate(value);
    translucency = saturate(-value);
}

/// @brief 面の裏から当たった光が、薄い面を抜けてこちらへ出てくる明るさと、光の境目へ回り込む明るさ
/// @param N 面の法線（カメラ側）
/// @param V 面からカメラへの向き
/// @param L 面から光への向き
/// @param translucency 透けの強さ（0〜1）
float3 CalculateThinTranslucency(float3 N, float3 V, float3 L, float3 lightColor, float lightIntensity,
                                 float3 albedo, float translucency)
{
    // 裏から当たる分（拡散して抜ける）と、光の方を向いて見たときに前へ抜ける分
    const float NdotL = dot(N, L);
    const float back = saturate(-NdotL);
    const float forward = pow(saturate(dot(V, -L)), 4.0f);
    // 光の境目のあたりへ回り込む分（N・L を透けの半分だけ包む拡散と、ふつうの拡散の差）
    const float wrap = 0.5f * translucency;
    const float around = saturate((NdotL + wrap) / (1.0f + wrap)) - saturate(NdotL);
    return albedo * kTranslucencyInvPi * (translucency * (back + forward * 2.0f) + around) * lightColor * lightIntensity;
}

#endif // TRANSLUCENCY_INCLUDED
