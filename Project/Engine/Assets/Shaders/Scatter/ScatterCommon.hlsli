// ScatterCommon.hlsli
// 大量配置の CS が共有する形と計算。C++ 側は Graphics/Scatter/ScatterGpu.h と同じ並びにする。
#ifndef SCATTER_COMMON_HLSLI
#define SCATTER_COMMON_HLSLI

/// @brief 描かない個体の入れ物の番号
static const uint kScatterHidden = 0xFFFFFFFFu;

/// @brief 1 個の記録（C++ の ScatterInstance と同じ 32 バイト）
struct ScatterInstance
{
    float3 position;   ///< 根元の位置（ワールド）
    uint rotationXY;   ///< 四元数の x（下位 16 ビット）と y（上位 16 ビット）。符号付きの正規化
    uint rotationZW;   ///< 四元数の z（下位 16 ビット）と w（上位 16 ビット）
    float scale;       ///< 大きさ（3 軸とも同じ）
    uint typeVariant;  ///< 下位 16 ビットが種類、次の 8 ビットが種類の中のモデル
    uint seed;         ///< 種の番号
};

/// @brief 種類 1 つ（C++ の ScatterTypeGpu）
struct ScatterTypeGpu
{
    uint firstDrawable;  ///< 種類の最初のモデルの番号
    uint drawableCount;  ///< 種類のモデルの数（0 なら描かない）
    uint pad0;
    uint pad1;
};

/// @brief 描くモデル 1 つ（C++ の ScatterDrawableGpu）
struct ScatterDrawableGpu
{
    float3 boundsCenter;  ///< ローカルの外接球の中心
    float boundsRadius;   ///< ローカルの外接球の半径
    uint firstBucket;     ///< 段 0 の入れ物の番号（段 k は firstBucket + k）
    uint lodCount;        ///< LOD の段の数（1〜3）
    uint pad0;
    uint pad1;
};

/// @brief 間接描画 1 回（C++ の ScatterCommandGpu）
struct ScatterCommandGpu
{
    uint bucket;      ///< 行列を読む入れ物
    uint indexCount;  ///< 索引の数
    uint startIndex;  ///< 索引の始まり
    uint pad;
};

/// @brief 間接描画の引数 1 回分（行列のルート SRV＋DrawIndexedInstanced。32 バイト）
struct ScatterIndirectArgs
{
    uint2 matrixAddress;
    uint indexCountPerInstance;
    uint instanceCount;
    uint startIndexLocation;
    int baseVertexLocation;
    uint startInstanceLocation;
    uint pad;
};

/// @brief モデルの頂点シェーダーが読む行列（Object3d.hlsli の TransformationMatrix と同じ並び）
struct ScatterMatrices
{
    float4x4 WVP;
    float4x4 World;
    float4x4 WorldInversTranspose;
    float4x4 PrevWVP;
};

cbuffer ScatterParams : register(b0)
{
    float4x4 gViewProjection;      ///< 今のフレームのビュー射影（行ベクトルの規約）
    float4x4 gPrevViewProjection;  ///< 前のフレームのビュー射影（動きのベクトル用）
    float4 gFrustumPlanes[6];      ///< 視錐台の平面（xyz が内向きの法線、w が距離）
    float3 gCameraPosition;
    float gProjectionScale;        ///< 射影行列の [1][1]
    float gLod1Coverage;           ///< 画面の占める割合がこれ未満なら LOD1
    float gLod2Coverage;           ///< 画面の占める割合がこれ未満なら LOD2
    int gForcedLod;                ///< 0 以上ならその段に固定する。-1 で画面の大きさから選ぶ。-2 で段 0
    uint gFrustumCulling;          ///< 0 なら視錐台で間引かない
    uint gInstanceCount;
    uint gBucketCount;
    uint gCommandCount;
    uint gCapacity;                ///< 行列を置ける数
    uint2 gMatrixAddress;          ///< 行列の置き場の先頭の GPU アドレス（下位・上位）
    uint2 gPad;
};

/// @brief 乱数の混ぜ方（C++ の ScatterHash と同じ）
uint ScatterHash(uint value)
{
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    value *= 0x846ca68bu;
    value ^= value >> 16;
    return value;
}

float ScatterUnpackSnorm16(uint bits)
{
    const int value = int(bits << 16) >> 16;
    return max(float(value) / 32767.0f, -1.0f);
}

/// @brief 詰めた四元数を取り出す（長さ 1 に直す）
float4 ScatterRotation(ScatterInstance instance)
{
    const float4 q = float4(
        ScatterUnpackSnorm16(instance.rotationXY),
        ScatterUnpackSnorm16(instance.rotationXY >> 16),
        ScatterUnpackSnorm16(instance.rotationZW),
        ScatterUnpackSnorm16(instance.rotationZW >> 16));
    const float lengthSq = dot(q, q);
    return lengthSq > 0.0f ? q * rsqrt(lengthSq) : float4(0.0f, 0.0f, 0.0f, 1.0f);
}

/// @brief 四元数の回転を、行ベクトルに右から掛ける 3x3 にする（C++ の ScatterInstance::BuildWorldMatrix と同じ）
float3x3 ScatterRotationMatrix(float4 q)
{
    const float x = q.x;
    const float y = q.y;
    const float z = q.z;
    const float w = q.w;
    return float3x3(
        1.0f - 2.0f * (y * y + z * z), 2.0f * (x * y + w * z), 2.0f * (x * z - w * y),
        2.0f * (x * y - w * z), 1.0f - 2.0f * (x * x + z * z), 2.0f * (y * z + w * x),
        2.0f * (x * z + w * y), 2.0f * (y * z - w * x), 1.0f - 2.0f * (x * x + y * y));
}

/// @brief 記録から描くモデルの番号を引く（描かないなら kScatterHidden）
uint ScatterDrawableIndex(ScatterInstance instance, StructuredBuffer<ScatterTypeGpu> types)
{
    const ScatterTypeGpu type = types[instance.typeVariant & 0xFFFFu];
    if (type.drawableCount == 0) {
        return kScatterHidden;
    }
    const uint variant = min((instance.typeVariant >> 16) & 0xFFu, type.drawableCount - 1);
    return type.firstDrawable + variant;
}

/// @brief 視錐台で間引き、画面の大きさで LOD の段を選ぶ
/// @return 行列を入れる入れ物の番号（描かないなら kScatterHidden）
uint ScatterSelectBucket(ScatterInstance instance, ScatterDrawableGpu drawable)
{
    const float3x3 rotation = ScatterRotationMatrix(ScatterRotation(instance));
    const float3 center = instance.position + mul(drawable.boundsCenter * instance.scale, rotation);
    const float radius = drawable.boundsRadius * instance.scale;

    if (gFrustumCulling != 0) {
        [unroll]
        for (uint i = 0; i < 6; ++i) {
            if (dot(gFrustumPlanes[i].xyz, center) + gFrustumPlanes[i].w < -radius) {
                return kScatterHidden;
            }
        }
    }

    uint lod = 0;
    if (gForcedLod >= 0) {
        lod = uint(gForcedLod);
    }
    else if (gForcedLod == -1) {
        const float distance = length(center - gCameraPosition);
        if (distance > radius) {
            const float coverage = radius / distance * gProjectionScale;
            lod = coverage >= gLod1Coverage ? 0u : (coverage >= gLod2Coverage ? 1u : 2u);
        }
    }
    lod = min(lod, max(drawable.lodCount, 1u) - 1u);
    return drawable.firstBucket + lod;
}

/// @brief 記録から行列を作る
ScatterMatrices ScatterBuildMatrices(ScatterInstance instance)
{
    const float3x3 rotation = ScatterRotationMatrix(ScatterRotation(instance));
    const float s = instance.scale;
    const float3 p = instance.position;

    ScatterMatrices m;
    m.World = float4x4(
        float4(rotation[0] * s, 0.0f),
        float4(rotation[1] * s, 0.0f),
        float4(rotation[2] * s, 0.0f),
        float4(p, 1.0f));

    // 逆行列の転置: 3x3 は回転 / 大きさ、4 列目に逆の平行移動
    const float invScale = s > 0.0f ? 1.0f / s : 0.0f;
    m.WorldInversTranspose = float4x4(
        float4(rotation[0] * invScale, -dot(rotation[0], p) * invScale),
        float4(rotation[1] * invScale, -dot(rotation[1], p) * invScale),
        float4(rotation[2] * invScale, -dot(rotation[2], p) * invScale),
        float4(0.0f, 0.0f, 0.0f, 1.0f));

    m.WVP = mul(m.World, gViewProjection);
    m.PrevWVP = mul(m.World, gPrevViewProjection);
    return m;
}

#endif
