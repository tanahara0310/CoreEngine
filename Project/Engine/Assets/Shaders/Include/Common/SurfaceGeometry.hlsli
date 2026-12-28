#ifndef SURFACE_GEOMETRY_HLSLI
#define SURFACE_GEOMETRY_HLSLI

// ============================================================
// 画素に写っている面の、カメラから見た位置と、凹凸を含まない向き（デカールと雨の濡れが使う）
// ------------------------------------------------------------
// 【include する側の決まり】次の 5 つを宣言してから include すること。
//   float3 gRayOrigin            … 左上の画素を通る視線（奥行き 1m まで）
//   float3 gRayStepX・gRayStepY  … 右・下へ 1 画素進んだときの視線の変わり方
//   float2 gProjectionZW         … 深度をカメラからの奥行きへ直す値（proj._33, proj._43）
//   Texture2D<float> gSceneDepth … シーンの深度
// ============================================================

#include "DepthReconstruction.hlsli"

/// @brief 面の向きを、深度から求めた向きから G バッファの向きへ移し始める奥行きと、移し終わる奥行き [m]
static const float2 kFaceNormalFade = float2(50.0f, 100.0f);

/// @brief 画素を通る視線（奥行き 1m まで）
float3 PixelViewRay(uint2 pixel)
{
    return gRayOrigin + (float)pixel.x * gRayStepX + (float)pixel.y * gRayStepY;
}

/// @brief 画素に写っている面の、カメラから見た位置
float3 LoadSurfacePosition(int2 pixel, float ndcDepth)
{
    return PixelViewRay(uint2(pixel)) * LinearizeViewDepth(ndcDepth, gProjectionZW);
}

/// @brief 画素から axis の向きへ進んだときの、面の上の移動量
/// @details 前と後ろのうち、隣 2 画素の深度をまっすぐ延ばした値が画素の深度に近い方で測る。
///          平らな面の深度は画面の上でまっすぐ変わるので、隣にある別の面を選ばない
float3 SurfaceStep(int2 pixel, int2 axis, float ndcDepth, float3 position)
{
    const float2 forward = float2(gSceneDepth.Load(int3(pixel + axis, 0)), gSceneDepth.Load(int3(pixel + 2 * axis, 0)));
    const float2 backward = float2(gSceneDepth.Load(int3(pixel - axis, 0)), gSceneDepth.Load(int3(pixel - 2 * axis, 0)));
    const float forwardError = abs(2.0f * forward.x - forward.y - ndcDepth);
    const float backwardError = abs(2.0f * backward.x - backward.y - ndcDepth);
    return forwardError <= backwardError
        ? LoadSurfacePosition(pixel + axis, forward.x) - position
        : position - LoadSurfacePosition(pixel - axis, backward.x);
}

/// @brief 画素に写っている面の、凹凸を含まない向き（カメラの側を向く）
/// @param shadingNormal G バッファの法線
float3 LoadFaceNormal(int2 pixel, float ndcDepth, float3 position, float viewDepth, float3 shadingNormal)
{
    const float weight = saturate((kFaceNormalFade.y - viewDepth) / (kFaceNormalFade.y - kFaceNormalFade.x));
    if (weight <= 0.0f)
    {
        return shadingNormal;
    }
    float3 faceNormal = cross(SurfaceStep(pixel, int2(1, 0), ndcDepth, position),
        SurfaceStep(pixel, int2(0, 1), ndcDepth, position));
    const float length2 = dot(faceNormal, faceNormal);
    if (length2 <= 1.0e-20f)
    {
        return shadingNormal;
    }
    faceNormal *= (dot(faceNormal, position) > 0.0f) ? -rsqrt(length2) : rsqrt(length2);
    return normalize(lerp(shadingNormal, faceNormal, weight));
}

#endif // SURFACE_GEOMETRY_HLSLI
