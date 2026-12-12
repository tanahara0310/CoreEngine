#ifndef OCTAHEDRAL_HLSLI
#define OCTAHEDRAL_HLSLI

// ============================================================
// 八面体の写像：向き（単位ベクトル）と [-1,1]² の正方形の座標を行き来する
// 球を八面体に写し、下半分を四隅へ折り返して正方形に広げる
// ============================================================

/// @brief 各成分の符号（0 は正として扱う）
float2 OctahedralSignNotZero(float2 v)
{
    return float2(v.x >= 0.0f ? 1.0f : -1.0f, v.y >= 0.0f ? 1.0f : -1.0f);
}

/// @brief 単位ベクトルを [-1,1]² の座標へ畳む
float2 OctahedralEncode(float3 direction)
{
    const float l1 = abs(direction.x) + abs(direction.y) + abs(direction.z);
    float2 uv = direction.xy / max(l1, 1.0e-12f);
    if (direction.z < 0.0f)
    {
        uv = (1.0f - abs(uv.yx)) * OctahedralSignNotZero(uv);
    }
    return uv;
}

/// @brief [-1,1]² の座標を単位ベクトルへ戻す
float3 OctahedralDecode(float2 uv)
{
    float3 direction = float3(uv, 1.0f - abs(uv.x) - abs(uv.y));
    if (direction.z < 0.0f)
    {
        direction.xy = (1.0f - abs(direction.yx)) * OctahedralSignNotZero(direction.xy);
    }
    return normalize(direction);
}

#endif // OCTAHEDRAL_HLSLI
