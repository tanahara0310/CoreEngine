#pragma once

#include "Collision/CollisionLayer.h"
#include "GameObject/Component/Core/IComponent.h"
#include "Graphics/Cloth/ClothMesh.h"
#include "Graphics/Cloth/ClothSimulation.h"
#include "Reflection/Reflect.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace CoreEngine
{
    class MeshRendererComponent;
    class Model;
    class ModelResource;

    /// @brief 同じオブジェクトのモデルを、重力と風で揺れる布にする
    /// @details 再生中に、モデルの頂点を GPU の布の計算（ClothSimulation）の結果で置き換える。停止中は元の形で描く。
    ///          固定した所は持ち主と一緒に動く。描く材質は自動で両面になる。
    /// @note 骨で動くモデルには使えない。
    class ClothComponent final : public IComponent {
    public:
        static constexpr const char* kPinModeNames[] = {
            "上の辺", "下の辺", "左の辺", "右の辺", "上の両角", "頂点カラー", "なし",
        };

        const char* GetTypeName() const override { return "Cloth"; }

        REFLECT_BEGIN(ClothComponent, "布")
            REFLECT_ENUM_ACCESSOR("pinMode", "固定する所", GetPinMode, SetPinMode, kPinModeNames,
                p.tooltip = "持ち主と一緒に動く所。上下はモデルの Y、左右は X で見る（厚みの無い向きは Z で代える）。\n"
                            "頂点カラーは、赤が 0 の頂点を固定する。なしは、物の上にかぶせる布に使う")
            REFLECT_PROPERTY(settings_.density, "重さ", p.name = "density", p.range = Range(0.01f, 5.0f, 0.01f),
                p.tooltip = "1m² あたりの重さ [kg]。0.1 で薄い絹、0.4 で厚い生地。軽いほど風に流される")
            REFLECT_PROPERTY(settings_.stretchiness, "伸びやすさ", p.name = "stretchiness", p.range = Range(0.0f, 1.0f, 0.01f),
                p.tooltip = "0 で伸びない布。上げるとゴムのように伸びる")
            REFLECT_PROPERTY(settings_.stiffness, "曲がりにくさ", p.name = "stiffness", p.range = Range(0.0f, 1.0f, 0.01f),
                p.tooltip = "0 で絹、1 で革。大きいほど、ひだが大きくなる")
            REFLECT_PROPERTY(settings_.damping, "揺れの収まり", p.name = "damping", p.range = Range(0.0f, 10.0f, 0.05f),
                p.tooltip = "大きいほど早く止まる")
            REFLECT_PROPERTY(settings_.windScale, "風の効き", p.name = "windScale", p.range = Range(0.0f, 2.0f, 0.01f),
                p.tooltip = "シーンの風（r.Wind.Speed）に掛ける倍率。屋内の布は 0 にする")
            REFLECT_PROPERTY(settings_.inertia, "慣性の効き", p.name = "inertia", p.range = Range(0.0f, 1.0f, 0.01f),
                p.tooltip = "持ち主の動きに遅れる量。1 で本物どおり、0 で持ち主に付いたまま運ばれる")
            REFLECT_PROPERTY(settings_.gravityScale, "重力の倍率", p.name = "gravityScale", p.range = Range(-1.0f, 2.0f, 0.01f),
                p.tooltip = "0.5 でふわっと落ちる")
            REFLECT_PROPERTY(settings_.thickness, "厚み", p.name = "thickness", p.range = Range(0.0f, 0.2f, 0.001f),
                p.tooltip = "当たる物の表面から浮かせる距離 [m]。物の角が布から突き出るときは増やす（粒子の間隔の 0.4 倍くらいから出なくなる）")
            REFLECT_PROPERTY(settings_.friction, "摩擦", p.name = "friction", p.range = Range(0.0f, 2.0f, 0.01f),
                p.tooltip = "0 でつるつる滑る。大きいほど、かぶさった所から落ちにくい")
            REFLECT_ACCESSOR("layer", "当たりのレイヤー", GetLayerName, SetLayerName, p.stringChoices = &ListLayerNames,
                p.tooltip = "布をこのレイヤーの物として扱い、プロジェクト設定の当たりの表で当たる相手を決める。\n"
                            "Default は全部のレイヤーと当たる。トリガーと、布と同じオブジェクトのコライダーには当たらない")
            REFLECT_READONLY_ACCESSOR("particleCount", "粒子の数", GetParticleCount)
            REFLECT_READONLY_ACCESSOR("averageStretch", "伸びの平均 [%]", GetAverageStretch)
            REFLECT_READONLY_ACCESSOR("maxStretch", "いちばんの伸び [%]", GetMaxStretch)
        REFLECT_END()

        void Awake() override;
        void OnEnable() override;
        void OnDisable() override;
        void LateUpdate() override;
        bool RequiresComponent(const IComponent& other) const override;

        ClothPinMode GetPinMode() const { return pinMode_; }
        void SetPinMode(ClothPinMode mode) { pinMode_ = mode; }
        const ClothSettings& GetSettings() const { return settings_; }
        void SetSettings(const ClothSettings& settings) { settings_ = settings; }
        CollisionLayer GetLayer() const { return layer_; }
        void SetLayer(CollisionLayer layer) { layer_ = layer; }
        std::string GetLayerName() const;
        void SetLayerName(const std::string& name);

        /// @brief 布の粒子の数（再生して初めて布を作るまでは 0）
        int GetParticleCount() const;
        /// @brief 縦横の伸びの平均 [%]
        /// @note 読まれている間だけ GPU から読み戻す（数フレーム遅れる）。読み始めは 0。
        float GetAverageStretch() const;
        /// @brief いちばん伸びた所の伸び [%]（読み戻しは GetAverageStretch と同じ）
        float GetMaxStretch() const;

        /// @brief 計算での布の番号（ClothMeasurement::id）
        uint64_t GetClothId() const { return clothId_; }

        // ===== 計算のパス（ClothPass）が使う =====

        /// @brief 有効な布の部品の数（0 なら、パスはシーンの物を調べない）
        static int GetActiveCount() { return activeCount_; }

        /// @brief モデルの全部の材質を両面で描かせる
        void ApplyTwoSided();

        /// @brief 前に取り出してから進んだ時間 [s] を取り出す
        float TakePendingSeconds();

        /// @brief このフレームの計算の入力（モデルの頂点を布の計算で置き換えていなければ無し）
        std::optional<ClothFrameInput> BuildFrameInput() const;

    private:
        /// @brief 布にできるモデル（無い、または骨で動くモデルなら nullptr）
        Model* FindClothModel() const;
        static std::vector<std::string> ListLayerNames(const void* instance);
        ClothSimulation* FindSimulation() const;
        const ClothMeasurement* RequestMeasurement() const;

        /// @brief モデル・拡大率・固定する所が変わっていたら、布のデータを作り直す
        /// @return 使える布のデータがあれば true
        bool UpdateMesh(const Model& model);
        /// @brief 布が届く範囲を、画面に入っているかの判定に使う箱として渡す
        void UpdateBounds();
        /// @brief モデルの頂点を元の形に戻す
        void StopDeforming();

        inline static int activeCount_ = 0;

        ClothPinMode pinMode_ = ClothPinMode::TopEdge;
        ClothSettings settings_;
        CollisionLayer layer_ = CollisionLayer::Default;

        uint64_t clothId_ = 0;
        MeshRendererComponent* meshRenderer_ = nullptr;
        float pendingSeconds_ = 0.0f;
        bool warnedUnusable_ = false; ///< 布にできない訳をもうログに出したか

        std::shared_ptr<const ClothMesh> mesh_;
        const ModelResource* meshSource_ = nullptr; ///< mesh_ を作ったモデル
        Vector3 meshScale_{};                       ///< mesh_ を作ったときの拡大率
        ClothPinMode meshPinMode_ = ClothPinMode::TopEdge;
    };
}
