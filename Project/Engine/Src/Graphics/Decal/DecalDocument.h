#pragma once

#include "Graphics/Asset/AssetRef.h"
#include "Math/MathCore.h"
#include "Reflection/Reflect.h"
#include "Utility/JsonManager/JsonManager.h"

#include <cstdint>
#include <string>

namespace CoreEngine
{
    /// @brief 質感の画像の並び
    enum class DecalSurfaceMap : int32_t {
        Packed = 0, ///< 赤 = AO、緑 = 粗さ、青 = 金属度（glTF の並び）
        Roughness,  ///< 粗さだけの白黒
    };

    /// @brief 質感の画像の並びの名前（DecalSurfaceMap の並び）
    inline constexpr const char* kDecalSurfaceMapNames[] = { "まとめ（赤 AO・緑 粗さ・青 金属度）", "粗さだけ（白黒）" };

    /// @brief デカールのファイル（.decal）の中身
    /// @details 何を貼るか（画像・混ぜる強さ・角度）を持つ。どこに貼るかは部品「デカール」が持つ。
    struct DecalDocument {
        static constexpr const char* kReflectedTypeName = "DecalDocument";
        static Reflection::TypeDescriptor BuildTypeDescriptor();

        /// @brief 書き出す Ver
        static constexpr int kVersion = 1;
        /// @brief 絵の並びの列と行の上限
        static constexpr int kMaxGrid = 16;

        /// @name 色
        /// @{
        AssetRef<TextureAsset> colorTexture;        ///< 色の画像（空なら白）。アルファは濃さ
        AssetRef<TextureAsset> opacityTexture;      ///< 濃さの画像（あれば色のアルファの代わりに赤を使う）
        Vector4 color{ 1.0f, 1.0f, 1.0f, 1.0f };    ///< 色の画像に掛ける色
        float colorStrength = 1.0f;                 ///< 色を混ぜる強さ
        /// @}

        /// @name 凹凸
        /// @{
        AssetRef<TextureAsset> normalTexture;       ///< 法線の画像（空なら平ら）
        float normalScale = 1.0f;                   ///< 画像の傾きの倍率
        float normalStrength = 1.0f;                ///< 凹凸を混ぜる強さ
        float keepNormal = 1.0f;                    ///< 下の凹凸を残す割合（1 = 足し合わせる、0 = 置き換える）
        /// @}

        /// @name 質感
        /// @{
        AssetRef<TextureAsset> surfaceTexture;      ///< 質感の画像（空なら下の数値）
        DecalSurfaceMap surfaceMap = DecalSurfaceMap::Packed;
        float roughness = 0.5f;                     ///< 粗さ（質感の画像が無いとき）
        float metallic = 0.0f;                      ///< 金属度（質感の画像に入っていないとき）
        float roughnessStrength = 0.0f;             ///< 粗さを混ぜる強さ
        float metallicStrength = 0.0f;              ///< 金属度を混ぜる強さ
        float occlusionStrength = 0.0f;             ///< AO を掛ける強さ
        /// @}

        /// @name 発光
        /// @{
        AssetRef<TextureAsset> emissiveTexture;     ///< 発光の画像（空なら白）
        Vector4 emissiveColor{ 1.0f, 1.0f, 1.0f, 1.0f };
        float emissiveStrength = 0.0f;              ///< 発光を足す強さ
        /// @}

        /// @name 貼り方
        /// @{
        float fadeStartDegrees = 45.0f;             ///< 面が映す向きからこの角度より傾くと薄くなる
        float fadeEndDegrees = 70.0f;               ///< この角度で消える
        int32_t columns = 1;                        ///< 1 枚の画像に並べた絵の列の数
        int32_t rows = 1;                           ///< 行の数
        Vector3 placeSize{ 1.0f, 1.0f, 0.2f };      ///< 道具とスクリプトで貼るときの大きさ [m]
        /// @}

        DecalSurfaceMap GetSurfaceMap() const { return surfaceMap; }
        void SetSurfaceMap(DecalSurfaceMap map) { surfaceMap = map; }

        /// @brief 並べた絵の数
        int32_t GetCellCount() const { return columns * rows; }

        /// @brief 欄の値を使える範囲に収める
        void Clamp();

        json ToJson() const;
        /// @return 形が合わなければ false
        static bool FromJson(const json& data, DecalDocument& out);
        /// @return 開けない・形が合わなければ false
        static bool LoadFile(const std::string& path, DecalDocument& out);
        bool SaveFile(const std::string& path) const;
    };
}
