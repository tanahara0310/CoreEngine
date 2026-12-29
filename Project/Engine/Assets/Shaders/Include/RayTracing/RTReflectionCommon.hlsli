#ifndef RT_REFLECTION_COMMON_HLSLI
#define RT_REFLECTION_COMMON_HLSLI

// ============================================================
// 物の映り込み（レイトレーシング反射）のシェーダが共用する定数と部品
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
    uint gHistoryValid;        // 1 = 前のフレームの結果が使える
    float gMaxHistoryFrames;   // 前のフレームと重ねる数の上限
    float4x4 gPrevViewProj;    // 前のフレームの View * Projection
    float2 gJitterDelta;       // 今と前のフレームのジッタの差（NDC）
    float2 gProjectionZW;      // 深度をカメラからの奥行きへ直す値（proj._33, proj._43）
    float3 gRayOrigin;         // 左上の画素を通る視線（奥行き 1m まで）
    float gHalfRateRoughness;  // これ以上の粗さの面は 2x2 画素に 1 本だけ撃つ
    float3 gRayStepX;          // 右へ 1 画素進んだときの視線の変わり方
    uint gTileCountX;          // 横に並ぶ升の数
    float3 gRayStepY;          // 下へ 1 画素進んだときの視線の変わり方
    uint gWhiteNoise;          // 1 = 画素とフレームで関わりの無い乱数で撃つ（ざらつき取りを DLSS に任せるとき）
    float3 gPrevViewPosition;  // 前のフレームのカメラの位置
    float gThinRoughness;      // これ以上の粗さの面は、画素ごとに gThinKeepRate の確率で撃つ
    float3 gPrevRayOrigin;     // 前のフレームの視線（gRayOrigin と同じ形）
    float gThinKeepRate;       // 粗い面の画素がレイを撃つ確率
    float3 gPrevRayStepX;
    float gPad5_;
    float3 gPrevRayStepY;
    float gPad6_;
    // 当たった面を照らすライト（番号はヒープ内のインデックス。照らさないなら数が 0）
    uint gPointLightsIndex;
    uint gSpotLightsIndex;
    uint gAreaLightsIndex;
    uint gPointLightCount;
    uint gSpotLightCount;
    uint gAreaLightCount;
    uint gPointSpotShadowMask; // 影を落とすライトの印（下 16 ビット = 点光源 / 上 16 ビット = スポット）
    uint gAreaShadowMask;      // 影を落とすエリアライトの印
};

// 「当たった距離」の書き方：0 以上 = 距離 [m] / -1 = 撃っていない / -1.5 = 2x2 の代表のレイを使う /
//                          -2 以下 = 動く物に当たった（-2 - 距離）
static const float kNoReflectionRay = -1.0f;
static const float kSharedReflectionRay = -1.5f;
static const float kMovingHitOffset = 2.0f;

float EncodeHitDistance(float hitDistance, bool movingHit)
{
    return movingHit ? -kMovingHitOffset - hitDistance : hitDistance;
}

/// @brief レイを撃った画素か
bool HasReflectionRay(float encoded)
{
    return encoded >= 0.0f || encoded <= -kMovingHitOffset;
}

/// @brief 動く物に当たったか
bool IsMovingHit(float encoded)
{
    return encoded <= -kMovingHitOffset;
}

/// @brief 当たった距離 [m]
float DecodeHitDistance(float encoded)
{
    return encoded >= 0.0f ? encoded : max(-encoded - kMovingHitOffset, 0.0f);
}

/// @brief 仕上げの画像の「レイの結果を使う割合」を書く（動く物が映っている画素は負にする）
float EncodeReflectionWeight(float weight, bool movingImage)
{
    return movingImage ? -weight : weight;
}

/// @brief 升の 1 辺 [画素]
static const uint kReflectionTileSize = 8u;
/// @brief 撃つ段の 1 グループが受け持つ画素の数
static const uint kReflectionRaysPerGroup = 64u;
/// @brief 起動するグループを横に並べる数
static const uint kReflectionGroupsPerRow = 1024u;

/// @brief 画素（升）の位置を 1 つの値に詰める
uint PackPixel(uint2 pixel)
{
    return pixel.x | (pixel.y << 16);
}

/// @brief 画素がレイを撃つ確率
float ReflectionKeepRate(float roughness)
{
    return roughness >= gThinRoughness ? gThinKeepRate : 1.0f;
}

/// @brief PackPixel の逆
uint2 UnpackPixel(uint packed)
{
    return uint2(packed & 0xffffu, packed >> 16);
}

/// @brief 升の一覧（[0] = 数）から、スレッドが受け持つ画素を求める
/// @return 受け持つ画素があるか
bool GetReflectionTilePixel(StructuredBuffer<uint> tiles, uint2 groupId, uint2 groupThreadId, out uint2 pixel)
{
    pixel = uint2(0, 0);
    const uint index = groupId.y * kReflectionGroupsPerRow + groupId.x;
    if (index >= tiles[0])
    {
        return false;
    }
    pixel = UnpackPixel(tiles[1 + index]) * kReflectionTileSize + groupThreadId;
    return all(pixel < uint2(gWidth, gHeight));
}

/// @brief 2x2 画素のうち、このフレームに代表してレイを撃つ画素
uint2 SharedRayPixel(uint2 pixel)
{
    // となりの 2x2 とは違う場所から始め、4 フレームで一巡する
    const uint2 block = pixel >> 1;
    const uint turn = (gFrameIndex + block.x + 2u * block.y) & 3u;
    return (block << 1) + uint2(turn == 1u || turn == 2u ? 1u : 0u, turn == 1u || turn == 3u ? 1u : 0u);
}

/// @brief 水面の範囲の中で、水面より下にある点か
bool IsUnderwater(float3 position)
{
    return gWaterEnabled != 0 && position.y < gWaterHeight
        && all(abs(position.xz - gWaterRegion.xy) <= gWaterRegion.zw);
}

/// @brief 画面の画素の中心の NDC
float2 PixelToNDC(uint2 pixel)
{
    return ScreenUVToNDC((float2(pixel) + 0.5f) / float2(gWidth, gHeight));
}

/// @brief 画素を通る視線（奥行き 1m まで）
float3 ViewRay(float2 pixel)
{
    return gRayOrigin + gRayStepX * pixel.x + gRayStepY * pixel.y;
}

/// @brief カメラからの奥行き [m]
float ViewDepth(float ndcDepth)
{
    return LinearizeViewDepth(ndcDepth, gProjectionZW);
}

/// @brief 画素に写っている点のワールド座標（視線と奥行きから求める）
float3 PositionOnRay(uint2 pixel, float ndcDepth)
{
    return gViewPosition + ViewRay(float2(pixel)) * ViewDepth(ndcDepth);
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
