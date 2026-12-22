#ifndef RT_REFLECTION_COMMON_HLSLI
#define RT_REFLECTION_COMMON_HLSLI

// ============================================================
// 物の映り込み（レイトレーシング反射）の 3 本のシェーダが共用する定数と部品
// ============================================================

#include "../Common/DepthReconstruction.hlsli"

cbuffer RTReflectionConstants : register(b0)
{
    float4x4 gInvViewProj;     // View * Projection の逆行列（深度からワールド座標を戻す）
    float3 gViewPosition;      // カメラの位置
    uint gWidth;               // 画面の幅
    uint gHeight;              // 画面の高さ
    float gIntensity;          // レイの結果を使う割合
    float gMaxRoughness;       // これ以上の粗さの面では撃たない
    float gRoughnessFade;      // 粗さの上限の手前で、空の映り込みへ移す幅
    float gMaxRayDistance;     // レイの長さ [m]
    uint gWaterEnabled;        // 1 = 水面より下の画素では撃たない
    float gWaterHeight;        // 水面の高さ [m]
    uint gFrameIndex;          // 乱数の列の番号
    float4 gWaterRegion;       // xy = 水面の範囲の中心 / zw = 範囲の半分の幅
    float4 gBackgroundColor;   // 空が無いときに、当たらなかったレイが返す色（リニア）
    float gPixelsPerTangent;   // 画面の中心で、正面から tan の値 1 だけ離れた向きまでの画素の数
    uint gDenoise;             // 1 = まわりの画素とならす
    float gPad0_;
    float gPad1_;
};

/// @brief レイを撃っていない画素に書く「当たった距離」
static const float kNoReflectionRay = -1.0f;

/// @brief 画面の画素の中心の NDC
float2 PixelToNDC(uint2 pixel)
{
    return ScreenUVToNDC((float2(pixel) + 0.5f) / float2(gWidth, gHeight));
}

/// @brief 画素に写っている点のワールド座標
float3 PixelWorldPosition(uint2 pixel, float ndcDepth)
{
    return ReconstructWorldPosition(PixelToNDC(pixel), ndcDepth, gInvViewProj);
}

/// @brief G バッファの値から法線を取り出す
float3 DecodeGBufferNormal(float4 normalRoughness)
{
    return normalize(normalRoughness.rgb * 2.0f - 1.0f);
}

/// @brief 空の映り込みをレイの結果で置き換える割合（粗さの上限の手前で 0 へ下がる）
float ReflectionWeight(float roughness)
{
    return gIntensity * saturate((gMaxRoughness - roughness) / max(gRoughnessFade, 1.0e-4f));
}

/// @brief 映り込みが画面の上でぼける半径 [画素]（反射した光のおよそ半分が入る広さ）
/// @param alpha          粗さの 2 乗
/// @param distanceFactor 当たった距離 / (当たった距離 + カメラから面までの距離)
float ReflectionBlurRadius(float alpha, float distanceFactor)
{
    const float lobeTangent = 2.0f * alpha / max(1.0f - alpha * alpha, 0.1f);
    return lobeTangent * distanceFactor * gPixelsPerTangent;
}

#endif // RT_REFLECTION_COMMON_HLSLI
