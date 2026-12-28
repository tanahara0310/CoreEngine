#include "pch.h"
#include "DecalPass.h"

#include "Camera/View/ViewInfo.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Decal/DecalCVars.h"
#include "Graphics/Decal/DecalComponent.h"
#include "Graphics/Render/FrameBlackboard.h"
#include "Graphics/Render/GBuffer/GBufferManager.h"
#include "Graphics/Render/RenderGraph.h"
#include "Graphics/Render/RenderTarget/SceneDepth.h"
#include "Scene/SceneManager.h"

#include <optional>

namespace CoreEngine
{
    void DecalPass::DeclareResources(RenderGraphBuilder& builder, const RenderContext& context)
    {
        hasVisible_ = false;
        if (!DecalCVars::Enabled.Get() || DecalComponent::GetActiveCount() == 0 || !context.decalRenderer
            || !context.gBufferManager || !context.sceneDepth || !context.frameViews) {
            return;
        }
        const ViewInfo& view = context.frameViews->Get(context.viewSettings.viewType);
        GameObjectManager* const objects =
            context.sceneManager ? context.sceneManager->GetCurrentGameObjectManager() : nullptr;
        if (!view.isValid || !objects) {
            return;
        }

        draws_.clear();
        objects->ForEachComponent<DecalComponent>([this](DecalComponent& decal) {
            if (const std::optional<DecalDraw> draw = decal.BuildDraw()) {
                draws_.push_back(*draw);
            }
        });
        hasVisible_ = context.decalRenderer->Select(view, draws_);
        if (!hasVisible_) {
            return;
        }

        builder.Read(FrameBlackboard::SceneDepth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferMotionVector, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferNormalRoughness, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.WriteUAV(FrameBlackboard::GBufferAlbedoAO);
        builder.WriteUAV(FrameBlackboard::GBufferEmissiveMetallic);
    }

    void DecalPass::Execute(const RenderContext& context)
    {
        if (!hasVisible_) {
            return;
        }
        const GBufferManager& gBuffer = *context.gBufferManager;
        DecalTargets targets;
        targets.sceneDepth = context.sceneDepth->GetDepthSRVHandle();
        targets.motionVector = gBuffer.GetSRVHandle(GBufferManager::Target::MotionVector);
        targets.normalRoughness = gBuffer.GetSRVHandle(GBufferManager::Target::NormalRoughness);
        targets.albedoAO = gBuffer.GetUAVHandle(GBufferManager::Target::AlbedoAO);
        targets.emissiveMetallic = gBuffer.GetUAVHandle(GBufferManager::Target::EmissiveMetallic);
        targets.width = static_cast<uint32_t>(gBuffer.GetWidth());
        targets.height = static_cast<uint32_t>(gBuffer.GetHeight());
        context.decalRenderer->Render(
            context.cmdList, context.frameViews->Get(context.viewSettings.viewType), targets);
    }
}
