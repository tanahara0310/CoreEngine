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

    /// @brief 骨で動くモデルの体を、布に当たるカプセルの集まりにする
    /// @details カプセルは骨に付いて動き、シーンの全部の布に当たる。剛体やキャラクターの移動には関わらない。
    ///          カプセルが 1 つも無ければ、再生を始めたときにモデルの形から作る。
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
        void LateUpdate() override;
        bool RequiresComponent(const IComponent& other) const override;

        CollisionLayer GetLayer() const { return layer_; }
        void SetLayer(CollisionLayer layer) { layer_ = layer; }
        std::string GetLayerName() const;
        void SetLayerName(const std::string& name);

        std::vector<ClothBodyCapsule>& GetCapsules() { return capsules_; }

        /// @brief カプセルを、モデルの形に合わせて全部作り直す（同じオブジェクトの布にする所は含めない）
        /// @return 骨で動くモデルが無ければ false
        bool FitToModel();

        /// @brief モデルの骨の名前（骨で動くモデルが無ければ空）
        std::vector<std::string> ListJointNames() const;

        /// @brief 今の姿勢の、ワールドのカプセル（骨の見つからない物は飛ばす）
        ClothBodyInput BuildFrameInput() const;

        void SaveCapsulesToJson(json& parameters) const;
        void LoadCapsulesFromJson(const json& parameters);

    private:
        /// @brief 骨で動くモデル（無ければ nullptr）
        const Model* FindModel() const;
        static std::vector<std::string> ListLayerNames(const void* instance);

        MeshRendererComponent* meshRenderer_ = nullptr;
        uint64_t bodyId_ = 0;
        CollisionLayer layer_ = CollisionLayer::Default;
        std::vector<ClothBodyCapsule> capsules_;
        bool isFitTried_ = false; ///< 再生を始めてから、カプセルを自動で作ろうとしたか
    };
}
