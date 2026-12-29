#pragma once

#include "GameObject/Component/Core/IComponent.h"
#include "Graphics/Material/MaterialInstance.h"
#include "Math/Vector/Vector4.h"
#include "Reflection/Reflect.h"

namespace CoreEngine
{
class MeshRendererComponent;

/// @brief 頂点アニメーションの種類の表示名（VertexAnimationType の値の順）
inline constexpr const char* kVertexAnimationTypeNames[] = { "なし", "植物（風）", "海草（波の寄せ返し）", "魚（泳ぎ）" };

/// @brief 兄弟の `MeshRendererComponent` が持つマテリアルをまとめて操作するコンポーネント。
/// @details 実体（`MaterialInstance`）は `Model` が持つため、ここは全スロットへ一括適用する
///          操作の側だけを担う。α<1 のときブレンドモードを自動でアルファブレンドへ切り替える。
class MaterialComponent : public IComponent {
public:
    const char* GetTypeName() const override { return "Material"; }

    // 値の実体は MaterialInstance 側にあり、このクラスはメンバとして持たない。
    // だから記述子はメンバ式ではなく getter / setter で組み立てる
    REFLECT_BEGIN(MaterialComponent, "マテリアル")
        REFLECT_ACCESSOR("color", "ベースカラー", GetColor, SetColor,
            p.type = ::CoreEngine::Reflection::PropertyType::Color)
        REFLECT_ACCESSOR("metallic", "メタリック", GetMetallic, SetMetallic,
            p.range = Range(0.0f, 1.0f))
        REFLECT_ACCESSOR("roughness", "ラフネス", GetRoughness, SetRoughness,
            p.range = Range(0.0f, 1.0f))
        REFLECT_ACCESSOR("occlusionStrength", "オクルージョン", GetOcclusionStrength,
            SetOcclusionStrength, p.range = Range(0.0f, 1.0f))
        REFLECT_ACCESSOR("emissive", "エミッシブ", GetEmissive, SetEmissive,
            p.type = ::CoreEngine::Reflection::PropertyType::Color,
            p.flags = ::CoreEngine::Reflection::PropertyFlags::NoAlpha)
        REFLECT_ACCESSOR("lighting", "ライティング", IsLightingEnabled, SetLightingEnabled)
        REFLECT_ACCESSOR("normalMap", "法線マップ", IsNormalMapEnabled, SetNormalMapEnabled)
        REFLECT_ACCESSOR("dithering", "ディザリング", IsDitheringEnabled, SetDitheringEnabled)
        REFLECT_ACCESSOR("ditheringScale", "ディザリングの細かさ", GetDitheringScale, SetDitheringScale,
            p.range = Range(0.1f, 5.0f))
        REFLECT_ENUM_ACCESSOR("vertexAnimation", "頂点アニメーション", GetVertexAnimation, SetVertexAnimation,
            kVertexAnimationTypeNames,
            p.tooltip = "TEXCOORD_1/2 に揺れ・泳ぎのデータを持つモデル（CoreEngineGames の Tools/OkinawaBeach で作った植物・海草・魚）を動かす")
        REFLECT_ACCESSOR("vertexAnimStrength", "揺れの強さ", GetVertexAnimStrength, SetVertexAnimStrength,
            p.range = Range(0.0f, 3.0f))
        REFLECT_ACCESSOR("vertexAnimSpeed", "揺れの速さ", GetVertexAnimSpeed, SetVertexAnimSpeed,
            p.range = Range(0.1f, 3.0f))
        REFLECT_ACCESSOR("translucency", "透け", GetTranslucency, SetTranslucency,
            p.range = Range(0.0f, 1.0f),
            p.tooltip = "葉や草のような薄い面で、裏から当たる光が抜けて見える強さ。不透明と抜きの材質だけで効き、金属度は 0 として扱う")
        REFLECT_ACCESSOR("rayReflection", "まわりの物を映す", IsRayReflectionEnabled, SetRayReflectionEnabled,
            p.tooltip = "ガラスのような半透明の物に、まわりの物を鏡として映す（レイトレーシング反射が入のとき）。ラフネス 0.1 までは物がくっきり映り、0.25 以上は空の映り込みだけになる。不透明の物は、この印が無くても映る")
        REFLECT_ACCESSOR("twoSided", "両面", IsTwoSided, SetTwoSided,
            p.tooltip = "裏の面も描く。旗や紙のような厚みの無い板に使う。中の詰まった物に入れると、見えない裏の面まで描く分だけ重くなる")
        REFLECT_ACCESSOR("receivesDecals", "デカールを受ける", ReceivesDecals, SetReceivesDecals,
            p.tooltip = "汚れ・ひび・ポスターなどのデカールを、この面にも貼らせる。床の上を動く箱や扉のように、床のデカールが付くと困る物は切る。人・草・布・揺れる木には、入れていても貼られない")
        REFLECT_ACCESSOR("receivesRain", "雨に濡れる", ReceivesRain, SetReceivesRain,
            p.tooltip = "雨の部品があるシーンで、この面を濡らす。傘の内側や車の中のように、濡れると困る物は切る")
    REFLECT_END()

    /// @brief 兄弟のメッシュ描画を捕まえ、遅延適用していた値を反映する
    void Start() override;

    /// @brief 兄弟のメッシュ描画を使う
    bool RequiresComponent(const IComponent& other) const override;

    // ===== 一括設定（全マテリアルスロットへ適用） =====

    /// @brief PBR ファクターを設定（テクスチャ有りマテリアルではマップ値と乗算される）
    void SetPBR(float metallic, float roughness, float occlusionStrength = 1.0f);

    /// @brief ベースカラーを設定（α<1 で自動的にアルファブレンドへ切り替わる）
    void SetColor(const Vector4& color);

    /// @brief 法線マップの有効/無効
    void SetNormalMapEnabled(bool enable);

    /// @brief ライティングの有効/無効
    void SetLightingEnabled(bool enable);

    /// @brief PBR ファクターを 1 つずつ設定する（記述子から使う）
    void SetMetallic(float value);
    void SetRoughness(float value);
    void SetOcclusionStrength(float value);

    /// @brief エミッシブファクターを設定（RGB を使い、4 つ目は読まない）
    void SetEmissive(const Vector4& color);

    /// @brief ディザリングの有効/無効（α<1 のときのブレンドの切り替えも合わせて行う）
    void SetDitheringEnabled(bool enable);

    /// @brief ディザリングの細かさ
    void SetDitheringScale(float scale);

    /// @brief 頂点アニメーションの種類・振幅の倍率・速さの倍率（全マテリアルスロットへ適用）
    void SetVertexAnimation(VertexAnimationType type);
    void SetVertexAnimStrength(float strength);
    void SetVertexAnimSpeed(float speed);

    /// @brief 透け（全マテリアルスロットへ適用）
    void SetTranslucency(float value);

    /// @brief 半透明の物に、まわりの物を映すか（全マテリアルスロットへ適用）
    void SetRayReflectionEnabled(bool enable);

    /// @brief 裏の面も描くか（全マテリアルスロットへ適用）
    void SetTwoSided(bool enable);

    /// @brief デカールを貼らせるか（全マテリアルスロットへ適用）
    void SetReceivesDecals(bool enable);

    /// @brief 雨で濡らすか（全マテリアルスロットへ適用）
    void SetReceivesRain(bool enable);

    // ===== 取得 =====

    /// @brief 代表マテリアル（スロット 0）。モデル未ロードなら nullptr
    MaterialInstance* GetMaterial() const;

    // 実体があればそこから読み、メッシュ待ちの間は Start で反映する控えを返す。
    // 控えも無い場合はエンジン既定値（MaterialInstance の初期値と同じ）
    Vector4 GetColor() const;
    float GetMetallic() const;
    float GetRoughness() const;
    float GetOcclusionStrength() const;
    bool IsLightingEnabled() const;
    bool IsNormalMapEnabled() const;
    /// @brief エミッシブファクター（4 つ目は常に 1）
    Vector4 GetEmissive() const;
    bool IsDitheringEnabled() const;
    float GetDitheringScale() const;
    VertexAnimationType GetVertexAnimation() const;
    float GetVertexAnimStrength() const;
    float GetVertexAnimSpeed() const;
    float GetTranslucency() const;
    bool IsRayReflectionEnabled() const;
    bool IsTwoSided() const;
    bool ReceivesDecals() const;
    bool ReceivesRain() const;

private:
    /// @brief 全マテリアルスロットへ関数を適用する（未ロードなら false）
    bool ForEachMaterial(const std::function<void(MaterialInstance*)>& fn) const;

    /// @brief α<1 かつディザリング OFF ならアルファブレンドへ、それ以外はブレンドなしへ切り替える
    /// @note メッシュ描画のブレンドが「なし」「アルファ」以外なら変えない。
    void UpdateBlendModeForAlpha() const;

    /// @brief アルファのしきい値を、モデルの既定の値へ戻す
    void RestoreModelAlphaCutoff() const;

    mutable MeshRendererComponent* renderer_ = nullptr;

    // Start() より前に呼ばれた設定を保持して後で適用する
    // （AddComponent 直後にシーンが値を入れる書き方を許すため）
    struct PendingPBR { float metallic; float roughness; float occlusion; };
    std::optional<PendingPBR> pendingPBR_;
    std::optional<Vector4> pendingColor_;
    std::optional<bool> pendingNormalMap_;
    std::optional<bool> pendingLighting_;
    std::optional<Vector3> pendingEmissive_;
    std::optional<bool> pendingDithering_;
    std::optional<float> pendingDitheringScale_;
    std::optional<VertexAnimationType> pendingVertexAnimation_;
    std::optional<float> pendingVertexAnimStrength_;
    std::optional<float> pendingVertexAnimSpeed_;
    std::optional<float> pendingTranslucency_;
    std::optional<bool> pendingRayReflection_;
    std::optional<bool> pendingTwoSided_;
    std::optional<bool> pendingReceivesDecals_;
    std::optional<bool> pendingReceivesRain_;
};
}
