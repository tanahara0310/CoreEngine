#pragma once

#include "Collision/CollisionLayer.h"
#include "GameObject/Component/Core/IComponent.h"
#include "Graphics/Cloth/ClothMesh.h"
#include "Graphics/Cloth/ClothSimulation.h"
#include "Reflection/Reflect.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

struct ID3D12GraphicsCommandList;

namespace CoreEngine
{
    class MeshRendererComponent;
    class Model;
    class ModelResource;

    /// @brief 同じオブジェクトのモデルの全部か一部を、重力と風で揺れる布にする
    /// @details 再生中に、モデルの頂点を GPU の布の計算（ClothSimulation）の結果で置き換える。停止中は元の形で描く。
    ///          固定した所は、骨か持ち主と一緒に動く。布にする材質は自動で両面になる。
    ///          骨で動くモデルの体には、ClothBodyComponent のカプセルで当たる。
    class ClothComponent final : public IComponent {
    public:
        static constexpr const char* kPinModeNames[] = {
            "上の辺", "下の辺", "左の辺", "右の辺", "上の両角", "頂点カラー", "なし", "骨からの距離",
            "塗った値",
        };

        const char* GetTypeName() const override { return "Cloth"; }

        REFLECT_BEGIN(ClothComponent, "布")
            d.properties.push_back(MakeMaterialsProperty());
            REFLECT_PROPERTY(shape_.particleSpacing, "粗い布の間隔", p.name = "particleSpacing", p.range = Range(0.0f, 0.5f, 0.001f),
                p.tooltip = "布の計算に使う粒子の間隔 [m]。頂点から、この間隔でまばらに選んで計算し、細かい頂点はその面に付いて行かせる。\n"
                            "0 なら、頂点を全部そのまま計算する（1 枚 1,500 個くらいまでの布向け）。\n"
                            "厚みのある服（表と裏が 3cm より近い 2 枚の面）は、1 枚の布として計算する")
            REFLECT_ENUM_ACCESSOR("pinMode", "固定する所", GetPinMode, SetPinMode, kPinModeNames,
                p.tooltip = "持ち主と一緒に動く所。上下はモデルの Y、左右は X で見る（厚みの無い向きは Z で代える）。\n"
                            "頂点カラーは、赤が 0 の頂点を固定する。なしは、物の上にかぶせる布に使う。\n"
                            "骨からの距離は、選んだ骨に近い所を固定する。塗った値は、下の「塗る」の筆で決める。\n"
                            "布にしない材質の頂点と同じ位置にある所は、いつも固定する")
            REFLECT_PROPERTY(shape_.pinJoint, "固定する骨", p.name = "pinJoint", p.stringChoices = &ListJointNames,
                p.visibleWhen = &PinsByJoint, p.tooltip = "この骨に近い所を固定する")
            REFLECT_PROPERTY(shape_.pinRadius, "固定する範囲", p.name = "pinRadius", p.range = Range(0.0f, 2.0f, 0.005f),
                p.visibleWhen = &PinsByJoint, p.tooltip = "骨からこの距離までを固定する [m]。その先は、骨から遠いほど遠くまで動ける")
            REFLECT_PROPERTY(settings_.maxDistance, "いちばん大きい動ける距離", p.name = "maxDistance",
                p.range = Range(0.0f, 3.0f, 0.01f),
                p.tooltip = "骨と持ち主の動きだけで決まる形から、離れてよい距離の上限 [m]。0 で制限なし。\n"
                            "固定する所が頂点カラーなら、赤に掛けた値が頂点ごとの上限になる")
            REFLECT_PROPERTY(settings_.insideDistance, "内側へ入れる距離", p.name = "insideDistance",
                p.range = Range(0.0f, 3.0f, 0.01f), p.visibleWhen = &IsOnSkinnedModel,
                p.tooltip = "骨の動きだけで決まる形より、面の裏の側へ入ってよい距離 [m]。\n"
                            "小さいと体から浮いたままになり、大きいと体の形に沿う（体に入らないように、「布に当たる体」を付ける）")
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
            REFLECT_PROPERTY(settings_.clothGap, "布どうしの間隔", p.name = "clothGap", p.range = Range(0.0f, 0.1f, 0.001f),
                p.tooltip = "ほかの布と、自分の折り重なりから離す距離 [m]。0 なら、布どうしはすり抜ける。\n"
                            "重ねる布の両方に、0.01 くらいから入れる。片方だけなら、外側の布に入れる（入れた布だけがよける）。\n"
                            "始めから交わっている所は、ほどけない")
            REFLECT_ACCESSOR("layer", "当たりのレイヤー", GetLayerName, SetLayerName, p.stringChoices = &ListLayerNames,
                p.tooltip = "布をこのレイヤーの物として扱い、プロジェクト設定の当たりの表で当たる相手を決める。\n"
                            "Default は全部のレイヤーと当たる。トリガーと、布と同じオブジェクトのコライダーには当たらない")
            REFLECT_READONLY_ACCESSOR("particleCount", "粒子の数", GetParticleCount)
            REFLECT_READONLY_ACCESSOR("followerCount", "付いて行く頂点の数", GetFollowerCount)
            REFLECT_READONLY_ACCESSOR("averageStretch", "伸びの平均 [%]", GetAverageStretch)
            REFLECT_READONLY_ACCESSOR("maxStretch", "いちばんの伸び [%]", GetMaxStretch)
            REFLECT_METHOD("ResetShape", "最初の形へ戻す", ResetShape,
                m.tooltip = "揺れをやめて、今の姿勢の最初の形から始める。瞬間移動させた後や、布が引っ掛かったときに使う")
            REFLECT_METHOD("AddImpulse", "吹き飛ばす", AddImpulse,
                m.tooltip = "中心 [m]・届く距離 [m]・速さ [m/s]。中心から外へ速度を足す。端へ行くほど弱く、届く距離で 0 になる。\n"
                            "速さが負なら吸い寄せる。固定した所と、計算を休んでいる布には効かない")
            REFLECT_JSON(SavePaintToJson, LoadPaintFromJson)
        REFLECT_END()

        void Awake() override;
        void OnEnable() override;
        void OnDisable() override;
        void LateUpdate() override;
        bool RequiresComponent(const IComponent& other) const override;

        ClothPinMode GetPinMode() const { return shape_.pinMode; }
        void SetPinMode(ClothPinMode mode) { shape_.pinMode = mode; }
        const ClothShape& GetShape() const { return shape_; }
        void SetShape(const ClothShape& shape) { shape_ = shape; }
        const ClothSettings& GetSettings() const { return settings_; }
        void SetSettings(const ClothSettings& settings) { settings_ = settings; }
        CollisionLayer GetLayer() const { return layer_; }
        void SetLayer(CollisionLayer layer) { layer_ = layer; }
        std::string GetLayerName() const;
        void SetLayerName(const std::string& name);

        /// @brief 揺れをやめて、次のフレームに、今の姿勢の最初の形から始める
        void ResetShape() { needsReset_ = true; }
        /// @brief 1 点から外へ、布を吹き飛ばす（端へ行くほど弱い）
        /// @param center 中心（ワールド）
        /// @param radius 届く距離 [m]
        /// @param speed 中心で足す速さ [m/s]（負なら吸い寄せる）
        /// @note 次に布の時間が進むフレームで効く。計算を休んでいる布には効かない。
        void AddImpulse(const Vector3& center, float radius, float speed);

        void SavePaintToJson(json& parameters) const;
        void LoadPaintFromJson(const json& parameters);

        /// @brief 停止中でも、この布だけを揺らす（「試しに揺らす」）。再生を始めるとやめる。保存しない
        void SetPreviewing(bool isPreviewing);
        bool IsPreviewing() const { return isPreviewing_; }
        /// @brief 停止中の 1 フレームを進める（「試しに揺らす」の間は揺らし、やめたら最初の形へ戻す）
        /// @note 描画の準備より前に、フレームに 1 回呼ぶ。
        void AdvancePreview();

        /// @brief 今の設定で作った布のデータ（停止中でも作る）
        /// @return モデルが無いか、布にする三角形が無ければ nullptr
        std::shared_ptr<const ClothMesh> FindMesh();

        /// @brief 今の布が particleCount 個くらいの粒子になる、粗い布の間隔 [m]（布にする三角形が無ければ 0）
        float EstimateSpacing(uint32_t particleCount) const;

        /// @brief 骨と持ち主の動きだけで決まる、粒子の今の位置（ワールド。並びは FindMesh の粒子と同じ）
        /// @return 布のデータが無ければ空
        std::vector<Vector3> MakePosedParticles();

        /// @brief 粒子ごとの動ける割合（0 で固定、1 でいちばん大きい動ける距離まで）を手で決め、固定する所を「塗った値」にする
        /// @param ratios 並びは FindMesh の粒子と同じ（数が違えば何もしない）
        void SetPaintedRatios(std::span<const float> ratios);

        /// @brief 布の粒子の数（布を作るまでは 0）
        int GetParticleCount() const;
        /// @brief 粗い布の面に付いて行く頂点の数（粗い布でなければ 0）
        int GetFollowerCount() const;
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

        /// @brief 布にする材質を、両面で描かせてデカールを貼らせない。布でなくした材質は元へ戻す
        void MarkMaterials();

        /// @brief 前に取り出してから進んだ時間 [s] を取り出す
        float TakePendingSeconds();

        /// @brief このフレームの計算の入力を作る
        /// @return モデルの頂点を布の計算で置き換えていなければ無し
        std::optional<ClothFrameInput> BuildFrameInput() const;

        /// @brief 前のフレームの後に頼まれた、最初の形へ戻す・吹き飛ばすを input へ移す
        /// @param isAdvancing このフレームに布の時間が進むか（進まなければ、吹き飛ばすのは次へ回す）
        void TakeRequests(ClothFrameInput& input, bool isAdvancing);

        /// @brief 骨で動くモデルの頂点を、布の計算の前の状態にする（骨で動かないモデルには何もしない）
        /// @details 計算する布は、骨の変形をやり直して input へ入れる。休み始めた布は、骨だけで変形した形へ戻す
        /// @param wasResting 前のフレームから休んでいたか
        void PrepareSkinnedVertices(ID3D12GraphicsCommandList* cmdList, ClothFrameInput& input, bool wasResting) const;

        /// @brief 布が届く範囲（ワールド。どこまでも動く布なら無効な箱）
        BoundingBox GetWorldBounds() const;

    private:
        Model* FindModel() const;
        /// @brief 布を身に着けたキャラクター（自分か、いちばん近い親の、移動の部品を持つオブジェクト。いなければ nullptr）
        const GameObject* FindCharacter() const;
        static Reflection::PropertyDescriptor MakeMaterialsProperty();
        static std::vector<std::string> ListMaterialNames(const void* instance);
        static std::vector<std::string> ListJointNames(const void* instance);
        static std::vector<std::string> ListLayerNames(const void* instance);
        static bool PinsByJoint(const void* instance);
        static bool IsOnSkinnedModel(const void* instance);
        ClothSimulation* FindSimulation() const;
        const ClothMeasurement* RequestMeasurement() const;

        /// @brief 1 フレーム進める（布のデータを用意し、モデルの頂点を布の計算で置き換えさせる）
        void Advance(float deltaSeconds);
        /// @brief 布にできない・固定する所が無いことを、布のデータを作り直すたびに 1 度だけログに出す
        void WarnAboutMesh();
        /// @brief モデル・拡大率・布にする所・固定する所が変わっていたら、布のデータを作り直す
        /// @return 使える布のデータがあれば true
        bool UpdateMesh(const Model& model);
        /// @brief 布が届く範囲を、画面に入っているかの判定に使う箱として渡す
        void UpdateBounds(const Model& model);
        /// @brief モデルの頂点を元の形に戻す
        void StopDeforming();

        inline static int activeCount_ = 0;

        ClothShape shape_;
        ClothSettings settings_;
        CollisionLayer layer_ = CollisionLayer::Default;

        uint64_t clothId_ = 0;
        MeshRendererComponent* meshRenderer_ = nullptr;
        float pendingSeconds_ = 0.0f;
        bool needsReset_ = false;             ///< 次のフレームに最初の形から始めるか
        std::vector<ClothImpulse> impulses_;  ///< まだ計算へ渡していない、吹き飛ばす力
        bool isDeforming_ = false;            ///< モデルの頂点を布の計算で置き換えているか
        bool isPreviewing_ = false;           ///< 停止中でも揺らすか
        const Model* markedModel_ = nullptr;    ///< markedMaterials_ に布の印を付けたモデル
        std::vector<uint32_t> markedMaterials_; ///< 布の印を付けた材質の番号

        std::shared_ptr<const ClothMesh> mesh_;
        const ModelResource* meshSource_ = nullptr; ///< mesh_ を作ったモデル
        Vector3 meshScale_{};                       ///< mesh_ を作ったときの拡大率
        ClothShape meshShape_;                      ///< mesh_ を作ったときの、布にする所と固定する所
        bool isMeshChecked_ = false;                ///< mesh_ の具合をログに出したか
    };
}
