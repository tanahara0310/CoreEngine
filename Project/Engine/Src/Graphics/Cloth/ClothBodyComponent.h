#pragma once

#include "Collision/CollisionLayer.h"
#include "GameObject/Component/Core/IComponent.h"
#include "Graphics/Cloth/ClothBodyFitter.h"
#include "Graphics/Cloth/ClothColliderCollector.h"
#include "Reflection/Reflect.h"
#include "Utility/JsonManager/JsonManager.h"

#include <string>
#include <vector>

namespace CoreEngine
{
    class MeshRendererComponent;
    class Model;
    class ModelResource;

    /// @brief 骨で動くモデルの体を、布に当たるカプセルの集まりにする
    /// @details カプセルは骨に付いて動き、シーンの全部の布に当たる。剛体やキャラクターの移動には関わらない。
    ///          カプセルを 1 つも決めていなければ、モデルの形から自動で作った物を使う（保存しない）。
    class ClothBodyComponent final : public IComponent {
    public:
        /// 1 つの体に付けられるカプセルの数
        static constexpr size_t kMaxCapsules = 64;

        const char* GetTypeName() const override { return "ClothBody"; }

        REFLECT_BEGIN(ClothBodyComponent, "布に当たる体")
            REFLECT_ACCESSOR("layer", "当たりのレイヤー", GetLayerName, SetLayerName, p.stringChoices = &ListLayerNames,
                p.tooltip = "体をこのレイヤーの物として扱い、プロジェクト設定の当たりの表で、当たる布を決める")
            REFLECT_JSON(SaveCapsulesToJson, LoadCapsulesFromJson)
            REFLECT_PARTIAL()
        REFLECT_END()

        void Awake() override;
        bool RequiresComponent(const IComponent& other) const override;

        CollisionLayer GetLayer() const { return layer_; }
        void SetLayer(CollisionLayer layer) { layer_ = layer; }
        std::string GetLayerName() const;
        void SetLayerName(const std::string& name);

        /// @brief 手で決めたカプセル（空なら、自動で作った物を使う）
        std::vector<ClothBodyCapsule>& GetCapsules() { return capsules_; }

        /// @brief 手で決めたカプセルを、モデルの形から自動で作った物に置き換える
        /// @return 骨で動くモデルが無ければ false
        bool FitToModel();

        /// @brief モデルの骨の名前（骨で動くモデルが無ければ空）
        std::vector<std::string> ListJointNames() const;

        /// @brief 今の姿勢の、ワールドのカプセル（骨の見つからない物は飛ばす）
        ClothBodyInput BuildFrameInput();

        void SaveCapsulesToJson(json& parameters) const;
        void LoadCapsulesFromJson(const json& parameters);

    private:
        /// @brief 骨で動くモデル（無ければ nullptr）
        const Model* FindModel() const;
        /// @brief モデルの形から自動で作ったカプセル（同じオブジェクトの布にする所は含めない）
        const std::vector<ClothBodyCapsule>& GetFittedCapsules(const Model& model);
        static std::vector<std::string> ListLayerNames(const void* instance);

        MeshRendererComponent* meshRenderer_ = nullptr;
        uint64_t bodyId_ = 0;
        CollisionLayer layer_ = CollisionLayer::Default;
        std::vector<ClothBodyCapsule> capsules_;

        std::vector<ClothBodyCapsule> fittedCapsules_; ///< モデルの形から自動で作った物
        const ModelResource* fittedSource_ = nullptr;  ///< fittedCapsules_ を作ったモデル
        std::vector<std::string> fittedClothMaterials_; ///< fittedCapsules_ を作ったときの、布にする材質
        bool isModelChecked_ = false; ///< 骨で動かないモデルであることをログに出したか
    };
}
