#include "pch.h"
#include "ClothPass.h"

#include "Camera/View/ViewInfo.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Cloth/ClothBodyComponent.h"
#include "Graphics/Cloth/ClothComponent.h"
#include "Graphics/Cloth/ClothScheduler.h"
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
        /// 初めての布を、遠くや画面の外にあっても計算しておく時間 [s]
        constexpr float kFirstSeconds = 1.0f;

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
        cloths_.clear();
        float deltaSeconds = 0.0f;
        GameObjectManager* const objects =
            context.sceneManager ? context.sceneManager->GetCurrentGameObjectManager() : nullptr;
        if (objects) {
            objects->ForEachComponent<ClothComponent>([&](ClothComponent& cloth) {
                cloth.ApplyTwoSided();
                const float seconds = cloth.TakePendingSeconds();
                deltaSeconds = (std::max)(deltaSeconds, seconds);
                if (std::optional<ClothFrameInput> input = cloth.BuildFrameInput()) {
                    cloth.TakeRequests(*input, seconds > 0.0f);
                    inputs_.push_back(std::move(*input));
                    cloths_.push_back(&cloth);
                }
            });
        }
        if (simulation && !inputs_.empty()) {
            ChooseRates(context, deltaSeconds > 0.0f);
        }
        if (simulation) {
            bodies_.clear();
            const CollisionWorld* world = nullptr;
            if (!inputs_.empty() && deltaSeconds > 0.0f) {
                objects->ForEachComponent<ClothBodyComponent>(
                    [this](ClothBodyComponent& body) { bodies_.push_back(body.BuildFrameInput()); });
                world = FindCollisionWorld(*context.sceneManager, *objects);
            }
            simulation->Simulate(context.cmdList, context.frameNumber, inputs_, bodies_, world, deltaSeconds);
        }
        inputs_.clear();
        cloths_.clear();
    }

    void ClothPass::ChooseRates(const RenderContext& context, bool isAdvancing)
    {
        const ClothSimulation& simulation = *context.clothSimulation;
        const ViewInfo* const view = context.frameViews ? &context.frameViews->GameView() : nullptr;
        const ClothScheduler scheduler((view && view->isValid) ? view : nullptr, context.lightManager);
        for (size_t i = 0; i < inputs_.size(); ++i) {
            ClothFrameInput& input = inputs_[i];
            const std::optional<ClothSimulation::Progress> progress = simulation.FindProgress(input);
            input.rate = progress ? progress->rate : ClothRate::Full;
            // 時間が進まない間は、細かさを変えない
            if (progress && isAdvancing) {
                // どこまでも動く布は、画面の外から入ってくることがあるので、距離だけで休ませる
                const BoundingBox bounds = cloths_[i]->GetWorldBounds();
                const bool isBounded = bounds.IsValid();
                const BoundingBox reach = isBounded ? bounds : simulation.FindReach(input);
                input.rate = scheduler.Select(reach, isBounded, progress->rate);
                if (input.rate == ClothRate::Rest && progress->seconds < kFirstSeconds) {
                    input.rate = ClothRate::Half;
                }
                input.motionScale = scheduler.GetMotionScale(reach);
            }
            cloths_[i]->PrepareSkinnedVertices(context.cmdList, input, progress && progress->rate == ClothRate::Rest);
        }
    }
}
