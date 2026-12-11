#include "pch.h"
#include "TerrainGrassPipeline.h"

#include "Graphics/Pipeline/PipelineStateManager.h"
#include "Graphics/Render/GBuffer/GBufferManager.h"
#include "Graphics/RHI/Command/DeferredReleaseQueue.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/Shader/ShaderProgram.h"
#include "Graphics/Shader/ShaderReflectionData.h"
#include "Utility/Logger/Logger.h"

#include <iterator>

namespace CoreEngine
{
    namespace
    {
        std::weak_ptr<TerrainGrassPipeline>& SharedPipeline()
        {
            static std::weak_ptr<TerrainGrassPipeline> shared;
            return shared;
        }
    }

    std::shared_ptr<TerrainGrassPipeline> TerrainGrassPipeline::Acquire(GraphicsCore& graphics, ShaderProgramCache& shaders)
    {
        if (std::shared_ptr<TerrainGrassPipeline> existing = SharedPipeline().lock()) {
            return existing;
        }
        if (!graphics.CanUseMeshShaders()) {
            return nullptr;
        }
        std::shared_ptr<TerrainGrassPipeline> created(new TerrainGrassPipeline());
        if (!created->Initialize(graphics, shaders)) {
            return nullptr;
        }
        SharedPipeline() = created;
        return created;
    }

    TerrainGrassPipeline::~TerrainGrassPipeline()
    {
        if (!graphics_) {
            return;
        }
        // GPU が使い終えてから放す
        DeferredReleaseQueue& release = graphics_->DeferredRelease();
        release.PushForCurrentFrame(std::shared_ptr<void>(std::move(pipelineStates_)));
        release.PushForCurrentFrame(std::shared_ptr<void>(std::move(rootSignature_)));
    }

    bool TerrainGrassPipeline::Initialize(GraphicsCore& graphics, ShaderProgramCache& shaders)
    {
        Logger& log = Logger::GetInstance();
        graphics_ = &graphics;
        ID3D12Device* const device = graphics.GetDevice();

        const ShaderProgram* const program = shaders.GetOrCreateMesh(
            L"TerrainGrass.AS.hlsl", L"TerrainGrass.MS.hlsl", L"TerrainGrass.PS.hlsl", "TerrainGrass");
        if (!program) {
            return false;
        }

        RootSignatureConfig config;
        config.SetDefaultCBVStrategy(BindingStrategy::RootDescriptor);
        config.SetDefaultSRVStrategy(BindingStrategy::DescriptorTable);
        config.ConfigureResource("gGrassMaterials", BindingStrategy::RootDescriptor);
        config.ConfigureResource("gGrassChunks", BindingStrategy::RootDescriptor);
        config.ConfigureSampler("gColorMapSampler", SamplerConfig::LinearClamp());
        config.SetFlags(D3D12_ROOT_SIGNATURE_FLAG_NONE);

        rootSignature_ = std::make_shared<RootSignatureManager>();
        const RootSignatureBuildResult rootResult = rootSignature_->Build(device, program->GetReflection(), config);
        if (!rootResult.success) {
            log.Logf(LogLevel::Error, LogCategory::Graphics, "地形の草のルートシグネチャを作れません: {}", rootResult.errorMessage);
            return false;
        }
        terrainConstantsSlot_ = rootSignature_->GetRootSlot("gTerrain");
        grassConstantsSlot_ = rootSignature_->GetRootSlot("gGrass");
        heightMapSlot_ = rootSignature_->GetRootSlot("gHeightMap");
        controlMapSlot_ = rootSignature_->GetRootSlot("gControlMap");
        colorMapSlot_ = rootSignature_->GetRootSlot("gColorMap");
        materialsSlot_ = rootSignature_->GetRootSlot("gGrassMaterials");
        chunksSlot_ = rootSignature_->GetRootSlot("gGrassChunks");

        // 葉は両面を描く
        pipelineStates_ = std::make_shared<PipelineStateManager>();
        PipelineStateBuilder builder = pipelineStates_->CreateBuilder();
        builder.SetDebugName("TerrainGrass")
            .SetRasterizer(D3D12_CULL_MODE_NONE, D3D12_FILL_MODE_SOLID)
            .SetDepthStencil(true, true)
            .SetPrimitiveTopology(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE)
            .SetRenderTargetFormats(GBufferManager::kRenderTargetFormats,
                static_cast<UINT>(std::size(GBufferManager::kRenderTargetFormats)));
        if (!builder.BuildMesh(device, program->GetAS(), program->GetMS(), program->GetPS(), rootSignature_->GetRootSignature())) {
            log.Logf(LogLevel::Error, LogCategory::Graphics, "地形の草の PSO を作れません");
            return false;
        }
        pipelineState_ = pipelineStates_->GetPipelineState();
        return true;
    }

    void TerrainGrassPipeline::Bind(ID3D12GraphicsCommandList* cmdList) const
    {
        cmdList->SetGraphicsRootSignature(rootSignature_->GetRootSignature());
        cmdList->SetPipelineState(pipelineState_);
    }
}
