#pragma once

#include <cstdint>

#include "Graphics/Shader/CBufferLayout.h"
#include "Math/Vector/Vector3.h"
#include "Math/Vector/Vector4.h"

namespace CoreEngine
{
    /// @brief ヒットシェーディングのインスタンス表の 1 行（TLAS のインスタンスと同じ並び）
    /// @details HLSL 側 Include/RayTracing/RTSceneTables.hlsli の RTHitInstance と 1:1
    struct RTHitInstance {
        Vector4 objectToWorld[3];      ///< TLAS と同じ行優先 3×4
        uint32_t vertexBufferIndex;    ///< 頂点バッファ（ByteAddressBuffer）のヒープ内インデックス
        uint32_t indexBufferIndex;     ///< 索引バッファ（ByteAddressBuffer）のヒープ内インデックス
        uint32_t firstSubMesh;         ///< サブメッシュ表の先頭（BLAS の形 GeometryIndex() の 0 番）
        uint32_t subMeshCount;         ///< サブメッシュ数（BLAS の形の数）
        uint32_t flags;                ///< kRTHitInstanceFlag* の組み合わせ
    };
    static constexpr Cb::Field kRTHitInstanceFields[] = {
        CB_FIELD(RTHitInstance, objectToWorld), CB_FIELD(RTHitInstance, vertexBufferIndex),
        CB_FIELD(RTHitInstance, indexBufferIndex), CB_FIELD(RTHitInstance, firstSubMesh),
        CB_FIELD(RTHitInstance, subMeshCount), CB_FIELD(RTHitInstance, flags),
    };
    CB_VERIFY_STRIDE(RTHitInstance, kRTHitInstanceFields);

    /// @brief ヒットシェーディングのサブメッシュ表の 1 行（BLAS の形 1 つと、その材質）
    /// @details HLSL 側 Include/RayTracing/RTSceneTables.hlsli の RTHitSubMesh と 1:1
    struct RTHitSubMesh {
        uint32_t firstTriangle;          ///< 索引バッファ内の先頭の三角形（PrimitiveIndex() の 0 番）
        uint32_t triangleCount;          ///< 三角形の数
        uint32_t baseColorTextureIndex;  ///< ベースカラーテクスチャのヒープ内インデックス（kRTHitNoTexture = 無し）
        uint32_t emissiveTextureIndex;   ///< エミッシブテクスチャのヒープ内インデックス（kRTHitNoTexture = 無し）
        Vector4 baseColor;               ///< ベースカラーファクター（rgba）
        Vector4 uvTransformU;            ///< 変換後の u = dot(xyz, (u, v, 1))
        Vector4 uvTransformV;            ///< 変換後の v = dot(xyz, (u, v, 1))
        Vector3 emissive;                ///< エミッシブファクター
        float metallic;                  ///< 金属性ファクター
        float roughness;                 ///< 粗さファクター
        float alphaCutoff;               ///< アルファがこれ以下の所は抜く
        uint32_t flags;                  ///< kRTHitSubMeshFlag*
        uint32_t metallicRoughnessTextureIndex; ///< 金属性（B）・粗さ（G）テクスチャのヒープ内インデックス（kRTHitNoTexture = 無し）
        uint32_t normalTextureIndex;     ///< 法線テクスチャのヒープ内インデックス（kRTHitNoTexture = 使わない）
        uint32_t occlusionTextureIndex;  ///< AO テクスチャ（R）のヒープ内インデックス（kRTHitNoTexture = 無し）
        float occlusionStrength;         ///< AO の強さ（0 = AO なし）
        float pad;
    };
    static constexpr Cb::Field kRTHitSubMeshFields[] = {
        CB_FIELD(RTHitSubMesh, firstTriangle), CB_FIELD(RTHitSubMesh, triangleCount),
        CB_FIELD(RTHitSubMesh, baseColorTextureIndex), CB_FIELD(RTHitSubMesh, emissiveTextureIndex),
        CB_FIELD(RTHitSubMesh, baseColor), CB_FIELD(RTHitSubMesh, uvTransformU),
        CB_FIELD(RTHitSubMesh, uvTransformV), CB_FIELD(RTHitSubMesh, emissive),
        CB_FIELD(RTHitSubMesh, metallic), CB_FIELD(RTHitSubMesh, roughness),
        CB_FIELD(RTHitSubMesh, alphaCutoff), CB_FIELD(RTHitSubMesh, flags),
        CB_FIELD(RTHitSubMesh, metallicRoughnessTextureIndex), CB_FIELD(RTHitSubMesh, normalTextureIndex),
        CB_FIELD(RTHitSubMesh, occlusionTextureIndex), CB_FIELD(RTHitSubMesh, occlusionStrength),
        CB_FIELD(RTHitSubMesh, pad),
    };
    CB_VERIFY_STRIDE(RTHitSubMesh, kRTHitSubMeshFields);

    /// @brief テクスチャが無いことを表すヒープ内インデックス
    inline constexpr uint32_t kRTHitNoTexture = 0xFFFFFFFFu;
    /// @brief ライティングする材質（0 ならアンリット）
    inline constexpr uint32_t kRTHitSubMeshFlagLit = 1u << 0;
    /// @brief ディザで抜く材質（しきい値 0.5 で抜く）
    inline constexpr uint32_t kRTHitSubMeshFlagDither = 1u << 1;
    /// @brief 動く物（スキンメッシュ）。濡れ跡を付けない
    inline constexpr uint32_t kRTHitSubMeshFlagMoving = 1u << 2;
    /// @brief アルファで抜ける所がありうる（ベースカラーのテクスチャが透明を持ちうるか、色のアルファがしきい値以下）
    inline constexpr uint32_t kRTHitSubMeshFlagAlphaTest = 1u << 3;
    /// @brief 両面の材質（裏から当たっても、表と同じように照らす）
    inline constexpr uint32_t kRTHitSubMeshFlagTwoSided = 1u << 4;
    /// @brief 雨に濡れない材質
    inline constexpr uint32_t kRTHitSubMeshFlagRejectRain = 1u << 5;
    /// @brief 動いている形の決まった不透明な物（TLAS の印 RTInstanceMask::kMovingSolid と同じ物）
    inline constexpr uint32_t kRTHitInstanceFlagMoving = 1u << 0;

    /// @brief 材質の表 2 本のヒープ内インデックス（シェーダーの RTSceneTables へ渡す）
    struct RTHitTableIndices {
        uint32_t instanceTable = kRTHitNoTexture;  ///< StructuredBuffer<RTHitInstance>
        uint32_t subMeshTable = kRTHitNoTexture;   ///< StructuredBuffer<RTHitSubMesh>

        /// @brief 2 本ともそろっているか
        bool IsValid() const { return instanceTable != kRTHitNoTexture && subMeshTable != kRTHitNoTexture; }
    };
}
