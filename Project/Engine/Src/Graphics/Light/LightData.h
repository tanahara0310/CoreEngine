#pragma once

#include "Graphics/Shader/CBufferLayout.h"
#include "Graphics/Shader/CBufferReflectionCheck.h"
#include "Light.h"
#include "Math/MathCore.h"
#include <cstdint>

/// @brief StructuredBuffer 用のライトデータ構造体群（純粋な GPU 転送フォーマット）
/// オーサリング表現は Light.h の Light 構造体が担い、LightManager::UpdateAll() が
/// 物理単位（lx / cd / nt）→ シェーダー単位への変換・cos 変換・基底導出を行って
/// 本構造体へ詰め替える。CPU 専用の状態はここに置かないこと。
/// レイアウトは HLSL 側 LightStructures.hlsli と 1:1 で一致させる（bool は uint32_t）。

namespace CoreEngine
{
    /// @brief ディレクショナルライトのデータ構造体（StructuredBuffer用）
    struct DirectionalLightData {
        Vector4 color;        // ライトの色（大気透過率適用済みの実効色）
        Vector3 direction;    // ライトの方向（正規化済み）
        float intensity;      // 輝度（シェーダー単位。lx から変換済み）
        uint32_t enabled;     // 有効フラグ（HLSL の bool = 4 バイト）
        float padding[3];     // パディング（HLSL 側 float3 padding）
    };
    static_assert(sizeof(DirectionalLightData) == 48,
        "DirectionalLightData は HLSL 側 LightStructures.hlsli の 48 バイトストライドと一致させること");

    static constexpr Cb::Field kDirectionalLightDataFields[] = {
        CB_FIELD(DirectionalLightData, color), CB_FIELD(DirectionalLightData, direction),
        CB_FIELD(DirectionalLightData, intensity), CB_FIELD(DirectionalLightData, enabled),
        CB_FIELD(DirectionalLightData, padding),
    };
    CB_VERIFY_STRIDE(DirectionalLightData, kDirectionalLightDataFields);

    /// @brief 点光源・スポット・エリアのライト 1 灯（HLSL 側 LightStructures.hlsli の LocalLight と 1:1）
    struct LocalLightData {
        Vector3 position;           ///< 光源の中心 [m]
        float range;                ///< 届く距離 [m]（0 = 使わない行）
        Vector3 color;              ///< 色 × 正面の強さ（シェーダー単位。シェーダーで逆二乗を掛けると照度。貼る絵の平均の色も掛けてある）
        uint32_t flags;             ///< 下 2 ビット = LightType、上 16 ビット = 影を始める距離 [mm]、ほかは k*Flag の印
        Vector3 direction;          ///< スポットの向き・配光の真下・エリアの発光面の法線（正規化済み）
        float cosOuter;             ///< スポットの外角の cos
        Vector3 right;              ///< エリアの発光面の右・管の軸・配光の水平角 0 度の向き（正規化済み）
        float cosInner;             ///< スポットの内角の cos
        float halfWidth;            ///< エリアの発光面の幅の半分・点光源とスポットの光る管の長さの半分 [m]
        float halfHeight;           ///< エリアの発光面の高さの半分 [m]
        float sourceRadius;         ///< 点光源・スポットの光る球・管の半径 [m]
        float volumetricScattering; ///< 霧を照らす強さの倍率
        Vector3 textureScale;       ///< 貼る絵の値に掛けて、color に対する割合にする値
        uint32_t emissionIndex;     ///< 配光の表の番号か、貼る絵のヒープ内の番号

        static constexpr uint32_t kTypeMask = 3u;         ///< flags のうち LightType が入っている所
        static constexpr uint32_t kCastsShadowFlag = 4u;  ///< 影を落とす
        static constexpr uint32_t kMovedFlag = 8u;        ///< 前のフレームから、位置・向き・形のどれかが変わった
        static constexpr uint32_t kHasProfileFlag = 16u;  ///< 向きごとの強さを配光の表から引く
        static constexpr uint32_t kHasTextureFlag = 32u;  ///< 発光面に絵を貼る
        static constexpr uint32_t kShadowStartShift = 16u; ///< 影を始める距離 [mm] が入っている所の、下からのビット数
        static constexpr uint32_t kMaxShadowStart = 0xFFFFu; ///< 影を始める距離の上限 [mm]

        LightType GetType() const { return static_cast<LightType>(flags & kTypeMask); }
        /// @brief 光の出どころを囲む球の半径（エリアは発光面の対角の半分、光る管は長さの半分、ほかは 0）
        float GetExtentRadius() const;
        bool operator==(const LocalLightData& other) const;
        /// @brief 光と影の当たり方が同じか（色・強さ・印は比べない）
        bool HasSameShape(const LocalLightData& other) const;
    };
    static_assert(sizeof(LocalLightData) == 96,
        "LocalLightData は HLSL 側 LightStructures.hlsli の 96 バイトストライドと一致させること");

    static constexpr Cb::Field kLocalLightDataFields[] = {
        CB_FIELD(LocalLightData, position), CB_FIELD(LocalLightData, range), CB_FIELD(LocalLightData, color),
        CB_FIELD(LocalLightData, flags), CB_FIELD(LocalLightData, direction), CB_FIELD(LocalLightData, cosOuter),
        CB_FIELD(LocalLightData, right), CB_FIELD(LocalLightData, cosInner), CB_FIELD(LocalLightData, halfWidth),
        CB_FIELD(LocalLightData, halfHeight), CB_FIELD(LocalLightData, sourceRadius),
        CB_FIELD(LocalLightData, volumetricScattering), CB_FIELD(LocalLightData, textureScale),
        CB_FIELD(LocalLightData, emissionIndex),
    };
    CB_VERIFY_STRIDE(LocalLightData, kLocalLightDataFields);

    /// @brief ライトの数と、画面用のライトの格子・影の格子の引き方（HLSL 側 LightStructures.hlsli の LightCounts と 1:1）
    struct LightCounts {
        uint32_t directionalLightCount;
        uint32_t gridLightCount; ///< 画面用の格子に入っているライトの数（0 = 格子を読まない）
        uint32_t gridDebugView;  ///< 1 = 画素の升に入っているライトの数を色で出す
        uint32_t padding;
        uint32_t gridSize[3];    ///< 升の数（横・縦・奥行き）
        float gridSliceScale;    ///< log2(奥行き) に掛けて段の番号にする値
        Vector2 gridTileScale;   ///< 画面の UV に掛けて升の番号にする値
        float gridSliceBias;     ///< 段の番号に足す値
        float padding2;
        Vector4 gridViewZ;       ///< ワールドの位置からカメラからの奥行きを求める値
        Matrix4x4 gridViewProj;  ///< 格子を作ったときの View * Projection
        uint32_t shadowVolumeSize[3];  ///< 影の格子の升の数（横・縦・奥行き。奥行きが 0 = 影の格子を読まない）
        float shadowVolumeLogScale;    ///< log2(1 + 奥行き × shadowVolumeDepthScale) に掛けて、奥行きの升の並びの中の割合にする値
        Vector2 shadowVolumeUvScale;   ///< 画面の UV に掛けて、影の格子の UV にする値
        float shadowVolumeDepthScale;  ///< 手前ほど薄い升にする度合い ÷ 影の格子が届く奥行き [m]
        float padding3;
    };

    static constexpr Cb::Field kLightCountsFields[] = {
        CB_FIELD(LightCounts, directionalLightCount), CB_FIELD(LightCounts, gridLightCount),
        CB_FIELD(LightCounts, gridDebugView), CB_FIELD(LightCounts, padding), CB_FIELD(LightCounts, gridSize),
        CB_FIELD(LightCounts, gridSliceScale), CB_FIELD(LightCounts, gridTileScale),
        CB_FIELD(LightCounts, gridSliceBias), CB_FIELD(LightCounts, padding2), CB_FIELD(LightCounts, gridViewZ),
        CB_FIELD(LightCounts, gridViewProj), CB_FIELD(LightCounts, shadowVolumeSize),
        CB_FIELD(LightCounts, shadowVolumeLogScale), CB_FIELD(LightCounts, shadowVolumeUvScale),
        CB_FIELD(LightCounts, shadowVolumeDepthScale), CB_FIELD(LightCounts, padding3),
    };
    CB_VERIFY_LAYOUT(LightCounts, kLightCountsFields);
    CB_BIND_HLSL(LightCounts, kLightCountsFields, "gLightCounts");
}
