#pragma once

#include "GameObject/Component/Core/IComponent.h"
#include "Graphics/Asset/AssetRef.h"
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
    ///       向きはこのコンポーネントの値で、「回転に合わせる」を入れたときだけオブジェクトの回転から決める。
    class LightComponent : public IComponent
    {
    public:
        /// @brief 種類の名前（`LightType` の並び）
        static constexpr const char* kLightTypeNames[] = {
            "平行光源", "点光源", "スポットライト", "エリアライト",
        };

        /// @brief 強さの単位の名前（`LightIntensityUnit` の並び）
        static constexpr const char* kIntensityUnitNames[] = {
            "標準（cd・エリアは nt）", "ルーメン [lm]", "カンデラ [cd]", "ニト [nt]", "配光データの倍率",
        };

        const char* GetTypeName() const override { return "Light"; }

        REFLECT_BEGIN(LightComponent, "ライト")
            REFLECT_VERSION(2)
            REFLECT_UPGRADE(UpgradeSavedParameters)
            REFLECT_ENUM_ACCESSOR("type", "種類", GetLightType, SetLightType, kLightTypeNames)
            REFLECT_ACCESSOR("color", "色", GetColor, SetColor,
                p.type = ::CoreEngine::Reflection::PropertyType::Color,
                p.flags = ::CoreEngine::Reflection::PropertyFlags::NoAlpha)
            REFLECT_PROPERTY(light_.useTemperature, "色温度を使う",
                p.tooltip = "色に、色温度の光の色を掛ける（色を白にすると、その色温度の光そのものになる）")
            REFLECT_PROPERTY(light_.temperature, "色温度", p.range = Range(1700.0f, 20000.0f, 10.0f),
                p.visibleWhen = &UsesTemperature,
                p.tooltip = "光の色を温度で決める [K]。ろうそく 1900・電球 2800・蛍光灯の白 4200・昼の光 6500・日陰 8000")
            REFLECT_ENUM_ACCESSOR("intensityUnit", "強さの単位", GetIntensityUnit, SetIntensityUnit, kIntensityUnitNames,
                p.visibleWhen = &IsLocal,
                p.tooltip = "電球や灯具の箱に書かれた明るさはルーメン（60W 形の電球 = 810 lm）。単位を変えると、明るさが同じになるように強さも直る。"
                    "「配光データの倍率」は、配光のファイルに書かれた明るさの何倍かで決める")
            REFLECT_ACCESSOR("intensity", "強さ", GetIntensity, SetIntensity, p.range = Speed(10.0f),
                p.tooltip = "平行光源は照度 [lx]（快晴の太陽 = 100000）。ほかは「強さの単位」で選んだ単位")
            REFLECT_ACCESSOR("profile", "配光", GetProfileAsset, SetProfileAsset,
                p.assetType = ::CoreEngine::AssetType::LightProfile, p.visibleWhen = &IsPointOrSpot,
                p.tooltip = "灯具が向きごとにどれだけ強く光るかのデータ（照明の会社が配る .ies）。「向き」が灯具の真下になる")
            REFLECT_PROPERTY(alignToRotation_, "回転に合わせる",
                p.tooltip = "光の向きを、オブジェクトの前（+Z）に合わせる。親や手に持った物と一緒に向きが変わる。"
                    "発光面の幅と光る管は、オブジェクトの右（+X）に沿う。切ると「向き」の値を使う")
            REFLECT_PROPERTY(light_.direction, "向き", p.range = Range(-1.0f, 1.0f, 0.01f), p.visibleWhen = &UsesOwnDirection)
            REFLECT_PROPERTY(light_.range, "届く距離", p.range = Range(0.0f, 1000.0f, 0.1f), p.visibleWhen = &IsLocal)
            REFLECT_PROPERTY(light_.innerConeAngleDeg, "内側の角度", p.range = Range(0.0f, 90.0f, 0.5f), p.visibleWhen = &IsSpot)
            REFLECT_PROPERTY(light_.outerConeAngleDeg, "外側の角度", p.range = Range(0.0f, 90.0f, 0.5f), p.visibleWhen = &IsSpot)
            REFLECT_PROPERTY(light_.areaWidth, "発光面の幅", p.range = Range(0.0f, 100.0f, 0.1f), p.visibleWhen = &IsArea)
            REFLECT_PROPERTY(light_.areaHeight, "発光面の高さ", p.range = Range(0.0f, 100.0f, 0.1f), p.visibleWhen = &IsArea)
            REFLECT_ACCESSOR("picture", "貼る絵", GetPictureAsset, SetPictureAsset,
                p.assetType = ::CoreEngine::AssetType::Texture, p.visibleWhen = &IsArea,
                p.tooltip = "発光面に貼る絵。看板や画面の色が、床や壁に映る")
            REFLECT_PROPERTY(light_.castShadows, "影を落とす",
                p.tooltip = "レイトレーシングの影を落とす（DXR 1.1 に対応した GPU だけ）")
            REFLECT_PROPERTY(light_.shadowStart, "影を始める距離", p.range = Range(0.0f, 10.0f, 0.01f), p.visibleWhen = &IsLocal,
                p.tooltip = "光源からこれより近い物は、影を落とさない [m]。"
                    "灯具や光る物の中に置いたライトが、その物に隠れて外へ届かないときに上げる")
            REFLECT_PROPERTY(light_.sourceRadius, "光源の大きさ", p.range = Range(0.0f, 5.0f, 0.01f), p.visibleWhen = &IsPointOrSpot,
                p.tooltip = "点光源とスポットの光る球・管の半径 [m]。大きいほど影の縁とつやがぼける。0 でくっきり")
            REFLECT_PROPERTY(light_.sourceLength, "光る管の長さ", p.range = Range(0.0f, 100.0f, 0.01f), p.visibleWhen = &IsPointOrSpot,
                p.tooltip = "蛍光灯のような、まっすぐな光る管の長さ [m]。0 で球")
            REFLECT_PROPERTY(light_.volumetricScatteringIntensity, "霧を照らす強さ", p.range = Range(0.0f, 10.0f, 0.01f),
                p.tooltip = "ボリュメトリックフォグを照らす強さ。1 で面と同じ明るさ・0 で霧を照らさない")
            REFLECT_PROPERTY(light_.castVolumetricShadow, "霧に影を落とす",
                p.tooltip = "平行光源が、ボリュメトリックフォグに物の影の筋を落とす（「影を落とす」も要る・DXR 1.1 に対応した GPU だけ）。"
                    "落とすのは条件を満たす平行光源のうちいちばん明るい 1 灯。"
                    "点光源・スポット・エリアは、「影を落とす」だけで霧にも影が付く")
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

        LightIntensityUnit GetIntensityUnit() const { return light_.intensityUnit; }
        void SetIntensityUnit(LightIntensityUnit unit);

        float GetIntensity() const { return light_.intensity; }

        /// @brief 今の単位での強さを入れる
        void SetIntensity(float intensity);

        /// @brief 配光（.ies）
        Reflection::AssetRefValue GetProfileAsset() const { return profile_.GetValue(); }
        void SetProfileAsset(const Reflection::AssetRefValue& value) { profile_.SetValue(value); }

        /// @brief 光の向きを、オブジェクトの回転に合わせるか
        bool GetAlignToRotation() const { return alignToRotation_; }
        void SetAlignToRotation(bool align) { alignToRotation_ = align; }

        /// @brief 発光面に貼る絵
        Reflection::AssetRefValue GetPictureAsset() const { return picture_.GetValue(); }
        void SetPictureAsset(const Reflection::AssetRefValue& value) { picture_.SetValue(value); }

        /// @brief 強さの単位を変えたら、明るさが同じになるように強さも直す
        void OnPropertyChanged(const Reflection::PropertyDescriptor& property) override;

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

        // インスペクタに出す欄を、種類とほかの値で選ぶ
        static bool IsLocal(const void* instance);
        static bool IsPointOrSpot(const void* instance);
        static bool IsSpot(const void* instance);
        static bool IsArea(const void* instance);
        static bool UsesTemperature(const void* instance);
        static bool UsesOwnDirection(const void* instance);

        /// @brief 指しているファイルが変わっていれば、配光と貼る絵の番号を引き直す
        void ResolveEmission(LightManager& manager);

        /// @brief エンジンから `LightManager` を引く（一度引いたら覚える）
        LightManager* ResolveManager() const;

        /// @brief 実体を作る
        /// @return 最大数に達していて作れなければ false
        bool CreateInstance(LightManager& manager);

        Light light_{};
        bool alignToRotation_ = false; ///< 光の向きを、オブジェクトの回転から決める
        AssetRef<LightProfileAsset> profile_;
        AssetRef<TextureAsset> picture_;
        Reflection::AssetRefValue resolvedProfile_; ///< light_.profileId を引いたときの指し先
        Reflection::AssetRefValue resolvedPicture_;
        LightIntensityUnit previousUnit_ = LightIntensityUnit::Standard; ///< 今の強さの値を入れたときの単位

        /// オブジェクトの名前（変わったときだけ実体の名前へ写す）
        std::string ownerName_;

        LightHandle handle_{};
        bool isAwake_ = false; ///< Awake を済ませたか
        mutable LightManager* lightManager_ = nullptr;

        /// 実体を持っているコンポーネント（Find で引く）
        static std::vector<LightComponent*> instances_;
    };
}
