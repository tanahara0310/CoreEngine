#pragma once

// G-Buffer の WorldPosition ターゲット削除に伴う深度ベースのワールド座標復元ヘルパー。
// 標準Z（near=0, far=1, クリア値=1.0）を前提とする。
// GodRayMarch.CS.hlsl / AerialPerspective.CS.hlsl と同じ変換式・NDC規約に合わせること。

/// @brief スクリーンUV（原点左上・Y下向き）からNDC座標（Y上向き）へ変換する
float2 ScreenUVToNDC(float2 uv)
{
    return float2(uv.x * 2.0f - 1.0f, (1.0f - uv.y) * 2.0f - 1.0f);
}

/// @brief NDC深度が背景（未描画ピクセル）かどうかを判定する
bool IsBackgroundDepth(float ndcDepth)
{
    return ndcDepth >= 0.9999999f;
}

/// @brief NDC深度を線形なビュー空間Z（カメラからの前方距離）へ変換する
/// @param ndcDepth 深度バッファの値（[0,1]、near=0/far=1）
/// @param projZW    float2(proj._33, proj._43)。MathCore::Matrix::PerspectiveFov では
///                  _33 = far/(far-near), _43 = -near*far/(far-near)
/// @details 行ベクトル規約の透視投影では ndcZ = _33 + _43/viewZ なので、
///          viewZ = _43 / (ndcZ - _33) で逆算できる。
///          4x4 逆行列を掛けてワールド座標を作る必要が無いぶん大幅に安い。
///          デノイザの深度重みのように「隣接ピクセル間の深度差」しか要らない場所で使う。
float LinearizeViewDepth(float ndcDepth, float2 projZW)
{
    // ndcDepth == _33 は far 平面（viewZ = 無限大）。背景は呼び出し側で弾く前提だが、
    // 0 除算だけは避ける。
    const float denom = ndcDepth - projZW.x;
    return projZW.y / (abs(denom) < 1.0e-9f ? -1.0e-9f : denom);
}

/// @brief NDC座標・深度・View*Projectionの逆行列からワールド座標を復元する
/// @param ndc NDC xy（x:[-1,1] 右方向, y:[-1,1] 上方向）
/// @param ndcDepth 深度バッファの値（[0,1]、near=0/far=1）
/// @param invViewProj View*Projection の逆行列（行ベクトル規約: p' = p * M）
float3 ReconstructWorldPosition(float2 ndc, float ndcDepth, float4x4 invViewProj)
{
    float4 wp = mul(float4(ndc, ndcDepth, 1.0f), invViewProj);
    return wp.xyz / wp.w;
}

/// @brief 画素に写っている面のワールド座標
float3 PixelWorldPositionFromDepth(int2 pixel, float ndcDepth, float2 screenSize, float4x4 invViewProj)
{
    return ReconstructWorldPosition(ScreenUVToNDC((float2(pixel) + 0.5f) / screenSize), ndcDepth, invViewProj);
}

/// @brief 画素から axis の向きへ 1 画素進んだときの、面の上の移動量
/// @details 前後の画素のうち、深度の近い方で測る（物の縁をまたがない）
float3 SurfaceStepFromDepth(Texture2D<float> depthTexture, int2 pixel, int2 axis, float ndcDepth, float3 worldPos,
    float2 screenSize, float4x4 invViewProj)
{
    const int2 forward = min(pixel + axis, int2(screenSize) - 1);
    const int2 backward = max(pixel - axis, int2(0, 0));
    const float forwardDepth = depthTexture.Load(int3(forward, 0));
    const float backwardDepth = depthTexture.Load(int3(backward, 0));
    const bool hasForward = any(forward != pixel);
    const bool hasBackward = any(backward != pixel);
    if (hasForward && (!hasBackward || abs(forwardDepth - ndcDepth) <= abs(backwardDepth - ndcDepth)))
    {
        return PixelWorldPositionFromDepth(forward, forwardDepth, screenSize, invViewProj) - worldPos;
    }
    return worldPos - PixelWorldPositionFromDepth(backward, backwardDepth, screenSize, invViewProj);
}

/// @brief 画素に写っている三角形の面の向き（カメラの側を向く）を深度から求める
/// @param normal    G バッファの法線
/// @param toViewer  面からカメラへの向き
/// @param tolerance 法線との差がこの角度 [rad] より小さければ、法線をそのまま返す（深度の細かさで決まる誤差）
float3 ReconstructFaceNormal(Texture2D<float> depthTexture, int2 pixel, float ndcDepth, float3 worldPos,
    float3 normal, float3 toViewer, float tolerance, float2 screenSize, float4x4 invViewProj)
{
    const float3 stepX = SurfaceStepFromDepth(
        depthTexture, pixel, int2(1, 0), ndcDepth, worldPos, screenSize, invViewProj);
    const float3 stepY = SurfaceStepFromDepth(
        depthTexture, pixel, int2(0, 1), ndcDepth, worldPos, screenSize, invViewProj);
    float3 faceNormal = cross(stepX, stepY);
    const float length2 = dot(faceNormal, faceNormal);
    if (length2 <= 1.0e-20f)
    {
        return normal;
    }
    faceNormal *= rsqrt(length2);
    faceNormal = (dot(faceNormal, toViewer) < 0.0f) ? -faceNormal : faceNormal;
    return (dot(faceNormal, normal) > cos(min(tolerance, 1.5f))) ? normal : faceNormal;
}
