#pragma once

#include "Math/MathCore.h"
#include <cmath>
#include <cstdint>
#include <string>

/// @brief ライトのオーサリング表現（統一 Light 構造体・物理単位）
/// GPU 転送レイアウト（LightData.h）から独立しており、LightManager が
/// UpdateAll() で毎フレーム GPU 用構造体へ変換（単位変換・cos 変換・基底導出）する。

namespace CoreEngine
{
    /// @brief ライトの種類
    enum class LightType : uint8_t {
        Directional,
        Point,
        Spot,
        Area,
    };

    /// @brief 強さ（Light::intensity）の単位（平行光源はいつも lx）
    enum class LightIntensityUnit : uint8_t {
        Standard,     ///< 種類の標準（点光源・スポット = cd / エリア = nt）
        Lumen,        ///< 光束 [lm]
        Candela,      ///< 正面の光度 [cd]
        Nit,          ///< 発光面の輝度 [nt = cd/m2]
        ProfileScale, ///< 配光のファイルに書かれた光度への倍率
    };

    /// @brief ライトの物理単位系と較正定数
    /// @details オーサリングは測光量（lx / cd / nt）で行い、GPU 転送時に従来の
    ///          シェーダー単位へ変換する。シェーダー単位はレンダラ内部専用で、
    ///          ACES・自動露出（EV 上限 8）が想定するシーンリファード値域を保つ。
    namespace LightUnits {
        /// @brief 快晴の太陽直下照度 [lx]（大気シーンの太陽の基準値）
        constexpr float kSunIlluminanceLux = 100000.0f;

        /// @brief 快晴の太陽をシェーダー単位で表した値（大気散乱の空の輝度と同じ単位）
        /// @details 露出 0 で、快晴の太陽に照らされた地面と空が中間の明るさに収まる値。
        constexpr float kSunShaderUnits = 7.0f;

        /// @brief 較正定数: 照度 [lx] → シェーダー単位の変換係数
        /// @details 100,000 lx を kSunShaderUnits に対応付ける。面を照らす光と空・雲・霧が
        ///          同じ単位になり、空の光（SH）も倍率 1 で面に当たる。
        constexpr float kShaderUnitsPerLux = kSunShaderUnits / kSunIlluminanceLux;

        /// @brief 古い保存データ（ライトと局所の霧の Ver 1・.vfx の Ver 1）の強さの換算係数
        constexpr float kLegacyShaderUnitsPerLux = 1.75f / kSunIlluminanceLux;

        /// @brief 古い保存データの空の値（atmosphereIntensity）で、照度 1 lx あたりの標準の空の明るさ
        constexpr float kLegacySkyUnitsPerLux = 20.0f / kSunIlluminanceLux;

        /// @brief 古い保存データの強さを、画面の明るさが同じになる今の強さへ直す
        constexpr float FromLegacyIntensity(float intensity) { return intensity * (kLegacyShaderUnitsPerLux / kShaderUnitsPerLux); }

        /// @brief 照度 [lx] → シェーダー単位（ディレクショナルライト）
        constexpr float LuxToShader(float lux) { return lux * kShaderUnitsPerLux; }

        /// @brief 光度 [cd] → シェーダー単位（ポイント / スポット）
        /// @details シェーダー側で 1/d² を掛けることで表面照度 [lx] 相当になる（E = I / d²）
        constexpr float CandelaToShader(float candela) { return candela * kShaderUnitsPerLux; }

        /// @brief 輝度 [nt = cd/m²] → シェーダー単位（エリア）
        /// @details 発光面の光度を I ≈ L・A（面法線方向のランバート面近似）とみなして
        ///          ポイントライトと同じ逆二乗経路に乗せる
        constexpr float NitToShader(float nit, float areaM2) { return nit * areaM2 * kShaderUnitsPerLux; }
    }

    /// @brief 全ライト共通のオーサリング表現
    /// @details intensity の単位は intensityUnit で決まる。標準の単位はライト種で異なる:
    ///          Directional = 照度 [lx] / Point・Spot = 光度 [cd] / Area = 輝度 [nt]
    struct Light {
        std::string name;                  ///< エディタ表示・FindLightByName 用
        LightType type = LightType::Point;
        bool enabled = true;

        Vector3 color = { 1.0f, 1.0f, 1.0f };      ///< リニア RGB（明るさは intensity に分離）
        float intensity = 0.0f;                    ///< 物理強度（単位は intensityUnit と type 依存。上記参照）
        LightIntensityUnit intensityUnit = LightIntensityUnit::Standard;
        bool useTemperature = false;               ///< 色に、色温度の光の色を掛ける
        float temperature = 6500.0f;               ///< 色温度 [K]

        Vector3 position = { 0.0f, 0.0f, 0.0f };   ///< Point / Spot / Area（Directional では未使用）
        Vector3 direction = { 0.0f, -1.0f, 0.0f }; ///< 光の向き（Area では発光面の法線、配光を使うなら灯具の真下）
        Vector3 right = { 0.0f, 0.0f, 0.0f };      ///< 発光面の右・光る管の軸・配光の水平角 0 度の向き（0 なら向きから決める）

        float range = 10.0f;               ///< 光の到達距離 [m]（Point / Spot / Area）
        float innerConeAngleDeg = 30.0f;   ///< スポット減衰開始角（半頂角）[deg]
        float outerConeAngleDeg = 45.0f;   ///< スポット外角（半頂角）[deg]
        float areaWidth = 2.0f;            ///< エリア発光面の幅 [m]
        float areaHeight = 2.0f;           ///< エリア発光面の高さ [m]
        bool castShadows = true;           ///< レイトレーシングの影を落とす
        float sourceRadius = 0.05f;        ///< 点光源・スポットの光る球・管の半径 [m]（大きいほど影の縁がぼける。0 でくっきり）
        float sourceLength = 0.0f;         ///< 点光源・スポットの光る管の長さ [m]（0 = 球）
        float shadowStart = 0.0f;          ///< 光源からこれより近い物は影を落とさない [m]（点光源・スポット・エリア）
        uint32_t profileId = 0;            ///< 点光源・スポットの配光（LightEmissionLibrary の番号。0 = 使わない）
        uint32_t pictureId = 0;            ///< エリアの発光面に貼る絵（LightEmissionLibrary の番号。0 = 使わない）
        float volumetricScatteringIntensity = 1.0f; ///< ボリュメトリックフォグを照らす強さ（0 で霧を照らさない）
        bool castVolumetricShadow = true;  ///< ボリュメトリックフォグに物の影を落とす（平行光源だけ。castShadows も要る）

        // ---- CPU 専用の役割フラグ（GPU には転送されない）----
        bool isAtmosphereSun = false;      ///< 大気散乱の太陽として扱う
        bool isAtmosphereMoon = false;     ///< 大気散乱の月（第2大気ライト）として扱う

        /// @brief 大気散乱（空・雲）の明るさの倍率
        /// @details 空・雲を照らす強さは LightUnits::LuxToShader(intensity) × skyScale。
        ///          1 で面を照らす光と同じ明るさになる（AtmosphereManager 側）。
        float skyScale = 1.0f;
    };

    /// @brief ライトの世代付きハンドル
    /// @details 削除されたライトへの参照は LightManager::GetLight() が nullptr を返すことで
    ///          検出できる（スロット再利用を世代番号で判別）。Light* を保持し続けるより安全。
    struct LightHandle {
        uint16_t index = UINT16_MAX;
        uint16_t generation = 0;

        bool IsValid() const { return index != UINT16_MAX; }
        bool operator==(const LightHandle& rhs) const {
            return index == rhs.index && generation == rhs.generation;
        }
        bool operator!=(const LightHandle& rhs) const { return !(*this == rhs); }
    };

    /// @brief 高度角と方位角から、太陽の光が進む向きを求める
    /// @param elevationDeg 高度角 [deg]（90 で天頂）
    /// @param azimuthDeg 方位角 [deg]（0 で +Z 側、90 で +X 側に太陽がある）
    /// @return 太陽から地表へ向かう正規化済みの向き
    inline Vector3 ComputeSunLightDirection(float elevationDeg, float azimuthDeg)
    {
        const float elevation = elevationDeg * MathCore::Constants::kDegToRad;
        const float azimuth = azimuthDeg * MathCore::Constants::kDegToRad;

        // 地表から太陽を見る向き
        const Vector3 toSun = {
            std::cos(elevation) * std::sin(azimuth),
            std::sin(elevation),
            std::cos(elevation) * std::cos(azimuth),
        };
        return Normalize(-toSun);
    }
}
