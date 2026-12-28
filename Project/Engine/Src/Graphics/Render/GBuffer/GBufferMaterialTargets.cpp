#include "pch.h"
#include "GBufferMaterialTargets.h"

#include "Graphics/Render/FrameBlackboard.h"
#include "Graphics/Render/GBuffer/GBufferManager.h"
#include "Graphics/Render/RenderGraph.h"
#include "Graphics/Render/RenderTarget/SceneDepth.h"

namespace CoreEngine
{
    GBufferMaterialTargets GBufferMaterialTargets::Build(const GBufferManager& gBuffer, const SceneDepth& sceneDepth)
    {
        GBufferMaterialTargets targets;
        targets.sceneDepth = sceneDepth.GetDepthSRVHandle();
        targets.motionVector = gBuffer.GetSRVHandle(GBufferManager::Target::MotionVector);
        targets.albedoAO = gBuffer.GetUAVHandle(GBufferManager::Target::AlbedoAO);
        targets.normalRoughness = gBuffer.GetUAVHandle(GBufferManager::Target::NormalRoughness);
        targets.emissiveMetallic = gBuffer.GetUAVHandle(GBufferManager::Target::EmissiveMetallic);
        targets.width = static_cast<uint32_t>(gBuffer.GetWidth());
        targets.height = static_cast<uint32_t>(gBuffer.GetHeight());
        return targets;
    }

    void GBufferMaterialTargets::Declare(RenderGraphBuilder& builder)
    {
        builder.Read(FrameBlackboard::SceneDepth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferMotionVector, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        builder.WriteUAV(FrameBlackboard::GBufferAlbedoAO);
        builder.WriteUAV(FrameBlackboard::GBufferNormalRoughness);
        builder.WriteUAV(FrameBlackboard::GBufferEmissiveMetallic);
    }
}
