#include "pch.h"
#include "ClothPass.h"

#include "GameObject/GameObjectManager.h"
#include "Graphics/Cloth/ClothComponent.h"
#include "Scene/Feature/CollisionFeature.h"
#include "Scene/Scene.h"
#include "Scene/SceneManager.h"

#include <algorithm>
#include <optional>
#include <utility>

namespace CoreEngine
{
    namespace
    {
        /// @brief 今のシーンの当たり判定の世界（このフレームのコライダーが登録済み）
        const CollisionWorld* FindCollisionWorld(const SceneManager& scenes, GameObjectManager& objects)
        {
            const Scene* const scene = dynamic_cast<const Scene*>(scenes.GetCurrentScene());
            CollisionFeature* const collision = scene ? scene->GetFeature<CollisionFeature>() : nullptr;
            return collision ? &collision->GetQueryWorld(objects) : nullptr;
        }
    }

    void ClothPass::Execute(const RenderContext& context)
    {
        // 布の形はビューに依らないので、フレームに 1 回だけ進める
        if (context.frameNumber == lastFrameNumber_) {
            return;
        }
        lastFrameNumber_ = context.frameNumber;

        ClothSimulation* const simulation = context.clothSimulation;
        const bool hasOldCloths = simulation && simulation->HasCloths();
        if (ClothComponent::GetActiveCount() == 0 && !hasOldCloths) {
            return;
        }

        inputs_.clear();
        float deltaSeconds = 0.0f;
        GameObjectManager* const objects =
            context.sceneManager ? context.sceneManager->GetCurrentGameObjectManager() : nullptr;
        if (objects) {
            objects->ForEachComponent<ClothComponent>([&](ClothComponent& cloth) {
                cloth.ApplyTwoSided();
                deltaSeconds = (std::max)(deltaSeconds, cloth.TakePendingSeconds());
                if (std::optional<ClothFrameInput> input = cloth.BuildFrameInput()) {
                    inputs_.push_back(std::move(*input));
                }
            });
        }
        if (simulation) {
            const CollisionWorld* const world = (objects && deltaSeconds > 0.0f)
                ? FindCollisionWorld(*context.sceneManager, *objects) : nullptr;
            simulation->Simulate(context.cmdList, context.frameNumber, inputs_, world, deltaSeconds);
        }
        inputs_.clear();
    }
}
