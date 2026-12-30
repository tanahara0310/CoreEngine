#pragma once

#include "GameObject/Component/Core/IComponent.h"
#include "Graphics/Light/Light.h"
#include "Reflection/Reflect.h"

#include <string>
#include <vector>

namespace CoreEngine
{
    class LightManager;

    /// @brief シーンのライト 1 灯を持つコンポーネント
    /// @details 値はこのコンポーネントだけが持ち、`SyncWithManager()` で `LightManager` の実体へ写す。
    ///          太陽・月を動かす側（Sky Atmosphere エディタ・昼夜サイクル）も、`Find()` で
    ///          このコンポーネントを引いて値を書く。
    /// @note 位置はオブジェクトの Transform が持つ。
    ///       向きは今はこのコンポーネントの値で、オブジェクトの回転からは決めていない。
    class LightComponent : public IComponent
    {
    public:
        /// @brief 種類の名前（`LightType` の並び）
        static constexpr const char* kLightTypeNames[] = {
            "平行光源", "点光源", "スポットライト", "エリアライト",
        };

        const char* GetTypeName() const override { return "Light"; }

        // 強さの単位は種類で違う（平行光源 = 照度 [lx] / 点光源・スポット = 光度 [cd] / エリア = 輝度 [nt]）
        REFLECT_BEGIN(LightComponent, "ライト")
            REFLECT_VERSION(2)
            REFLECT_UPGRADE(UpgradeSavedParameters)
            REFLECT_ENUM_ACCESSOR("type", "種類", GetLightType, SetLightType, kLightTypeNames)
            REFLECT_ACCESSOR("color", "色", GetColor, SetColor,
                p.type = ::CoreEngine::Reflection::PropertyType::Color,
                p.flags = ::CoreEngine::Reflection::PropertyFlags::NoAlpha)
            REFLECT_PROPERTY(light_.intensity, "強さ", p.range = Speed(10.0f),
                p.tooltip = "平行光源は照度 [lx]（快晴の太陽 = 100000）、点光源とスポットは光度 [cd]")
            REFLECT_PROPERTY(light_.direction, "向き", p.range = Range(-1.0f, 1.0f, 0.01f))
            REFLECT_PROPERTY(light_.range, "届く距離", p.range = Range(0.0f, 1000.0f, 0.1f))
            REFLECT_PROPERTY(light_.innerConeAngleDeg, "内側の角度", p.range = Range(0.0f, 90.0f, 0.5f))
            REFLECT_PROPERTY(light_.outerConeAngleDeg, "外側の角度", p.range = Range(0.0f, 90.0f, 0.5f))
            REFLECT_PROPERTY(light_.areaWidth, "発光面の幅", p.range = Range(0.0f, 100.0f, 0.1f))
            REFLECT_PROPERTY(light_.areaHeight, "発光面の高さ", p.range = Range(0.0f, 100.0f, 0.1f))
            REFLECT_PROPERTY(light_.castShadows, "影を落とす",
                p.tooltip = "レイトレーシングの影を落とす（DXR 1.1 に対応した GPU だけ）。"
                    "点光源・スポット・エリアは、画面に届くライトのうちカメラに近い 4 灯まで")
            REFLECT_PROPERTY(light_.sourceRadius, "光源の大きさ", p.range = Range(0.0f, 5.0f, 0.01f),
                p.tooltip = "点光源とスポットの光る球の半径 [m]。大きいほど影の縁がぼける。0 でくっきり")
            REFLECT_PROPERTY(light_.volumetricScatteringIntensity, "霧を照らす強さ", p.range = Range(0.0f, 10.0f, 0.01f),
                p.tooltip = "ボリュメトリックフォグを照らす強さ。1 で面と同じ明るさ・0 で霧を照らさない。"
                    "点光源・スポット・エリアは霧に影を落とさない")
            REFLECT_PROPERTY(light_.castVolumetricShadow, "霧に影を落とす",
                p.tooltip = "ボリュメトリックフォグに物の影の筋を落とす（平行光源だけ・「影を落とす」も要る・DXR 1.1 に対応した GPU だけ）。"
                    "落とすのは条件を満たす平行光源のうちいちばん明るい 1 灯")
            REFLECT_PROPERTY(light_.isAtmosphereSun, "大気の太陽")
            REFLECT_PROPERTY(light_.isAtmosphereMoon, "大気の月")
            REFLECT_PROPERTY(light_.skyScale, "空の明るさ", p.range = Range(0.0f, 4.0f, 0.01f),
                p.tooltip = "大気の太陽・月が空と雲を照らす強さの倍率。1 で面を照らす光（強さ）と同じ明るさ")
        REFLECT_END()

        /// @brief 点光源として作る
        LightComponent();

        /// @brief 種類を決めて作る（種類ごとの既定値が入る）
        explicit LightComponent(LightType type);

        ~LightComponent() override;

        /// @brief ライトの実体を作る（値が流し込まれた後に呼ばれる）
        void Awake() override;

        /// @brief 実体を点ける
        void OnEnable() override;

        /// @brief 実体を消す
        void OnDisable() override;

        /// @brief 値を実体へ写す
        /// @details 最大数に達していて実体を作れなかったライトは、空きができたときにここで作る
        /// @note `LightingFeature` が FrameStart に有効な全灯ぶん呼ぶ（停止中も回るので、
        ///       編集中でもインスペクタの変更がそのフレームの画に出る）。値を書いた側がすぐ写すときも呼ぶ。
        void SyncWithManager();

        LightType GetLightType() const { return light_.type; }

        /// @brief 種類を変える
        /// @note 実体へは次の同期で `LightManager::ChangeType` を通して写す。
        ///       変える先の種類が最大数に達していれば断られ、実体の種類へ戻る。
        void SetLightType(LightType type) { light_.type = type; }

        /// @brief 色（α は使わない）
        Vector4 GetColor() const;
        void SetColor(const Vector4& color);

        /// @brief 保存される側の値
        Light& Get() { return light_; }
        const Light& Get() const { return light_; }

        /// @brief `LightManager` が持つ実体（読むだけ。作れていなければ nullptr）
        const Light* GetLight() const;

        /// @brief 実体を持つコンポーネントをハンドルから引く（無ければ nullptr）
        static LightComponent* Find(LightHandle handle);

    private:
        /// @brief 古い Ver で保存した値を今の Ver の形へ直す
        /// @details Ver 2：空を別の値（atmosphereIntensity）で照らしていた大気の太陽・月は、照度をそのまま使い、
        ///          標準の空の明るさとの比を倍率（skyScale）にする。ほかのライトは、画面の明るさが同じになる強さへ直す
        static void UpgradeSavedParameters(uint32_t fromVersion, uint32_t toVersion, json& parameters);

        /// @brief エンジンから `LightManager` を引く（一度引いたら覚える）
        LightManager* ResolveManager() const;

        /// @brief 実体を作る
        /// @return 最大数に達していて作れなければ false
        bool CreateInstance(LightManager& manager);

        Light light_{};

        /// オブジェクトの名前（変わったときだけ実体の名前へ写す）
        std::string ownerName_;

        LightHandle handle_{};
        bool isAwake_ = false; ///< Awake を済ませたか
        mutable LightManager* lightManager_ = nullptr;

        /// 実体を持っているコンポーネント（Find で引く）
        static std::vector<LightComponent*> instances_;
    };
}
