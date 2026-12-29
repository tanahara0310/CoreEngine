#include "pch.h"
#include "RainSurfacePass.h"

#include "Camera/View/ViewInfo.h"
#include "GameObject/Component/Environment/RainPuddleVolumeComponent.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/Rain/RainSystem.h"
#include "Graphics/Render/GBuffer/GBufferMaterialTargets.h"
#include "Graphics/Render/RenderingTechnique/Lighting/DeferredLightingTechnique.h"
#include "Scene/SceneManager.h"

#include <algorithm>

namespace CoreEngine
{
    namespace
    {
        /// @brief 今のシーンの水たまりの範囲を、カメラに近い順に集める（多い分は遠い物から外す）
        void CollectPuddleVolumes(
            const RenderContext& context, const Vector3& cameraPosition, std::vector<RainGpu::PuddleVolume>& volumes)
        {
            volumes.clear();
            const GameObjectManager* const objects =
                context.sceneManager ? context.sceneManager->GetCurrentGameObjectManager() : nullptr;
            for (const RainPuddleVolumeComponent* const component : RainPuddleVolumeComponent::GetActive()) {
                const GameObject* const owner = component->GetOwner();
                if (owner->GetObjectManager() != objects || owner->IsMarkedForDestroy()) {
                    continue;
                }
                const RainPuddleVolumeComponent::Box box = component->GetBox();
                volumes.push_back({ .center = box.center, .amount = component->GetAmount(),
                    .axisX = Normalize(box.halfX), .axisY = Normalize(box.halfY), .axisZ = Normalize(box.halfZ),
                    .halfSize = { Length(box.halfX), Length(box.halfY), Length(box.halfZ) } });
            }
            if (volumes.size() > RainGpu::kMaxPuddleVolumes) {
                std::ranges::sort(volumes, {}, [&](const RainGpu::PuddleVolume& volume) {
                    return Length(volume.center - cameraPosition) - Length(volume.halfSize);
                });
                volumes.resize(RainGpu::kMaxPuddleVolumes);
            }
        }
    }

    void RainSurfacePass::DeclareResources(RenderGraphBuilder& builder, const RenderContext& context)
    {
        hasWetSurface_ = context.rainSystem && context.rainSystem->HasWetSurface() && context.gBufferManager
            && context.sceneDepth && context.frameViews && context.frameViews->Get(context.viewSettings.viewType).isValid;
        if (hasWetSurface_) {
            GBufferMaterialTargets::Declare(builder);
        }
    }

    void RainSurfacePass::Execute(const RenderContext& context)
    {
        if (!hasWetSurface_) {
            return;
        }
        const DeferredLightingTechnique::WetSurfaceBinding shore =
            DeferredLightingTechnique::ResolveWetSurface(context.waterSurfaceState, context.waterShoreMeshDisplacement);
        RainSurfaceInput input;
        input.targets = GBufferMaterialTargets::Build(*context.gBufferManager, *context.sceneDepth);
        input.water = context.waterSurfaceState;
        input.shoreWetness = context.dxCommon->GetUploadRing().AllocateConstants(shore.constants);
        input.swashWetness = shore.swashWetness;
        input.map = &context.rainSystem->GetMap();
        input.ripples = context.rainSystem->GetRippleMap().GetSlopes();
        const ViewInfo& view = context.frameViews->Get(context.viewSettings.viewType);
        CollectPuddleVolumes(context, view.position, puddleVolumes_);
        input.puddleVolumes = puddleVolumes_;
        context.rainSystem->GetSurfaceRenderer().Render(
            context.cmdList, view, context.rainSystem->GetState(), input);
    }
}
