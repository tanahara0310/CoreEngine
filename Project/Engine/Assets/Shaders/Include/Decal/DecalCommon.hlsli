// DecalCommon.hlsli
// デカールの定数・一覧と、箱の中の位置や濃さを求める関数。
// CPU 側 Graphics/Decal/DecalGpuTypes.h とメモリレイアウトを一致させること。
#ifndef DECAL_COMMON_HLSLI
#define DECAL_COMMON_HLSLI

cbuffer DecalConstants : register(b0)
{
    float3 gRayOrigin;    // 左上の画素を通る視線（奥行き 1m まで）
    uint gDecalCount;     // 貼る枚数
    float3 gRayStepX;     // 右へ 1 画素進んだときの視線の変わり方
    uint gWidth;          // 画面の幅
    float3 gRayStepY;     // 下へ 1 画素進んだときの視線の変わり方
    uint gHeight;         // 画面の高さ
    float2 gProjectionZW; // 深度をカメラからの奥行きへ直す値（proj._33, proj._43）
    float2 gPad0_;
};

/// @brief 貼るデカール 1 枚（位置はカメラから見た差で持つ）
struct DecalInstance
{
    float3 boxX;         // 箱の中の x（-0.5〜0.5）= dot(位置, boxX) + boxOffsetX
    float boxOffsetX;
    float3 boxY;
    float boxOffsetY;
    float3 boxZ;
    float boxOffsetZ;
    float3 forward;      // 映す向き（長さ 1）
    float opacity;       // 濃さ（距離で薄くした後）
    float3 color;        // 色の画像に掛ける色（リニア）
    uint colorTexture;   // 色の画像の番号
    float fadeStartCos;  // 面の向きと映す向きの角度で薄くし始める所の cos
    float fadeEndCos;    // 消える所の cos
    float2 pad;
};

/// @brief 画像が無いことを表す番号
static const uint kDecalNoTexture = 0xffffffffu;
/// @brief 箱の奥行きの端で薄くする幅（箱の奥行きに対する割合）
static const float kDecalDepthFade = 0.1f;

/// @brief 画素を通る視線（奥行き 1m まで）
float3 DecalViewRay(uint2 pixel)
{
    return gRayOrigin + (float)pixel.x * gRayStepX + (float)pixel.y * gRayStepY;
}

/// @brief カメラから見た位置を、箱の中の位置（箱の中は各成分が -0.5〜0.5）にする
float3 DecalBoxPosition(DecalInstance decal, float3 position)
{
    return float3(dot(position, decal.boxX) + decal.boxOffsetX,
        dot(position, decal.boxY) + decal.boxOffsetY,
        dot(position, decal.boxZ) + decal.boxOffsetZ);
}

/// @brief 箱の中の位置や、その変わり方を、絵の上の値にする（足す値は (0.5, 0.5)）
float2 DecalBoxToUV(float2 boxXY)
{
    return float2(boxXY.x, -boxXY.y);
}

/// @brief 箱の奥行きの端と、面の向きで決まる薄まり（0〜1）
/// @param boxZ       箱の中の奥行き（-0.5〜0.5）
/// @param faceNormal 面の向き（凹凸を含まない）
float DecalFade(DecalInstance decal, float boxZ, float3 faceNormal)
{
    const float depthFade = saturate((0.5f - abs(boxZ)) / kDecalDepthFade);
    const float facing = -dot(faceNormal, decal.forward);
    return depthFade * smoothstep(decal.fadeEndCos, decal.fadeStartCos, facing);
}

#endif // DECAL_COMMON_HLSLI
