#include "pch.h"
#include "ClothPass.h"

#include "GameObject/GameObjectManager.h"
#include "Graphics/Cloth/ClothComponent.h"
#include "Scene/SceneManager.h"

#include <algorithm>
#include <optional>
#include <utility>

namespace CoreEngine
{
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
            simulation->Simulate(context.cmdList, context.frameNumber, inputs_, deltaSeconds);
        }
        inputs_.clear();
    }
}
