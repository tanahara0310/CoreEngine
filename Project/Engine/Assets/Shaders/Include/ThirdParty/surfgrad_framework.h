// ============================================================
// hextiling.h が読む部品（円周率と、接空間の法線を高さの傾きへ直す関数）
// ============================================================
#ifndef SURFGRAD_FRAMEWORK_H
#define SURFGRAD_FRAMEWORK_H

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/// @brief 接空間の法線（y は画像の下向き）を、uv についての高さの傾き（dH/du, dH/dv）へ直す
/// @details z は x・y から作る（法線の画像は赤と緑だけの BC5）。z が小さすぎるときは傾きを ±128 までに抑える
float2 TspaceNormalToDerivative(float3 vM)
{
    const float scale = 1.0 / 128.0;
    const float z = sqrt(saturate(1.0 - dot(vM.xy, vM.xy)));
    const float zMa = max(z, scale * max(abs(vM.x), abs(vM.y)));
    return -vM.xy / zMa;
}

#endif // SURFGRAD_FRAMEWORK_H
