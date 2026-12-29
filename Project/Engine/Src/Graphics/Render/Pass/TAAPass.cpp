#include "pch.h"
#include "TAAPass.h"

#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Render/RenderGraph.h"
#include "Graphics/Render/RenderingTechnique/RenderingTechniqueManager.h"
#include "Graphics/Render/RenderingTechnique/RenderingTechniqueNames.h"
#include "Graphics/Render/RenderingTechnique/TAA/TAATechnique.h"
#include "Graphics/Upscaling/Upscaling.h"

namespace CoreEngine
{
    void TAAPass::DeclareResources(RenderGraphBuilder& builder, [[maybe_unused]] const RenderContext& context)
    {
        // 前の絵を重ねる超解像は、TAA の代わりになる
        if (Upscaling::IsTemporal()) {
            return;
        }
        // 現フレームの画・モーションベクター・深度・前フレームの履歴を読み、今フレームの履歴へ書く。
        builder.Read(FrameBlackboard::SceneColor, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferMotionVector, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::SceneDepth, D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        // 鏡のような面の見分け（物の映り込みを使わないフレームでは登録されない）
        builder.Read(FrameBlackboard::RTReflection, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferNormalRoughness, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::TAAHistory, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        builder.Write(FrameBlackboard::TAAOutput, D3D12_RESOURCE_STATE_RENDER_TARGET);
    }

    void TAAPass::Execute(const RenderContext& context)
    {
        if (!context.renderingTechniqueManager || Upscaling::IsTemporal()) {
            return;
        }

        auto* taa = context.renderingTechniqueManager->GetEnabledTechnique<TAATechnique>(RenderingTechniqueNames::TAA);
        if (!taa) {
            return;
        }

        D3D12_GPU_DESCRIPTOR_HANDLE taaOutput{};
        taa->Execute(context, taaOutput);
    }
}
