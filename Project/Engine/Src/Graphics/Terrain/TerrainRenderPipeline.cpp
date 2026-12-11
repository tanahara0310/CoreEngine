#include "pch.h"
#include "TerrainRenderPipeline.h"

#include "Graphics/Model/ModelData.h"
#include "Graphics/Pipeline/PipelineStateManager.h"
#include "Graphics/Primitive/NestedGridMesh.h"
#include "Graphics/Render/GBuffer/GBufferManager.h"
#include "Graphics/RHI/Command/DeferredReleaseQueue.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/Shader/ShaderProgram.h"
#include "Graphics/Shader/ShaderReflectionData.h"
#include "Utility/Logger/Logger.h"

#include <iterator>
#include <span>
#include <vector>

namespace CoreEngine
{
    namespace
    {
        std::weak_ptr<TerrainRenderPipeline>& SharedPipeline()
        {
            static std::weak_ptr<TerrainRenderPipeline> shared;
            return shared;
        }
    }

    std::shared_ptr<TerrainRenderPipeline> TerrainRenderPipeline::Acquire(GraphicsCore& graphics, ShaderProgramCache& shaders)
    {
        if (std::shared_ptr<TerrainRenderPipeline> existing = SharedPipeline().lock()) {
            return existing;
        }
        std::shared_ptr<TerrainRenderPipeline> created(new TerrainRenderPipeline());
        if (!created->Initialize(graphics, shaders)) {
            return nullptr;
        }
        SharedPipeline() = created;
        return created;
    }

    TerrainRenderPipeline::~TerrainRenderPipeline()
    {
        if (!graphics_) {
            return;
        }
        // GPU が使い終えてから放す
        DeferredReleaseQueue& release = graphics_->DeferredRelease();
        release.PushForCurrentFrame(std::move(vertexBuffer_));
        release.PushForCurrentFrame(std::move(indexBuffer_));
        release.PushForCurrentFrame(std::shared_ptr<void>(std::move(pipelineStates_)));
        release.PushForCurrentFrame(std::shared_ptr<void>(std::move(rootSignature_)));
    }

    bool TerrainRenderPipeline::Initialize(GraphicsCore& graphics, ShaderProgramCache& shaders)
    {
        Logger& log = Logger::GetInstance();
        graphics_ = &graphics;
        ID3D12Device* const device = graphics.GetDevice();

        // 材質の画像はヒープから番号で引く
        const ShaderProgram* const program = shaders.GetOrCreateGraphics(
            L"Terrain.VS.hlsl", L"Terrain.PS.hlsl", "Terrain", L"vs_6_6", L"ps_6_6");
        if (!program) {
            return false;
        }

        RootSignatureConfig config;
        config.SetDefaultCBVStrategy(BindingStrategy::RootDescriptor);
        config.SetDefaultSRVStrategy(BindingStrategy::DescriptorTable);
        config.ConfigureResource("gMaterials", BindingStrategy::RootDescriptor);
        config.ConfigureSampler("gSurfaceSampler", SamplerConfig::Anisotropic(8));
        config.ConfigureSampler("gColorMapSampler", SamplerConfig::LinearClamp());
        config.SetFlags(D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT
            | D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED);

        rootSignature_ = std::make_shared<RootSignatureManager>();
        const RootSignatureBuildResult rootResult = rootSignature_->Build(device, program->GetReflection(), config);
        if (!rootResult.success) {
            log.Logf(LogLevel::Error, LogCategory::Graphics, "地形のルートシグネチャを作れません: {}", rootResult.errorMessage);
            return false;
        }
        constantsSlot_ = rootSignature_->GetRootSlot("gTerrain");
        heightMapSlot_ = rootSignature_->GetRootSlot("gHeightMap");
        surfaceConstantsSlot_ = rootSignature_->GetRootSlot("gTerrainSurface");
        controlMapSlot_ = rootSignature_->GetRootSlot("gControlMap");
        colorMapSlot_ = rootSignature_->GetRootSlot("gColorMap");
        materialsSlot_ = rootSignature_->GetRootSlot("gMaterials");

        pipelineStates_ = std::make_shared<PipelineStateManager>();
        PipelineStateBuilder builder = pipelineStates_->CreateBuilder();
        builder.SetDebugName("Terrain")
            .SetInputLayoutFromReflection(program->GetReflection())
            .SetRasterizer(D3D12_CULL_MODE_BACK, D3D12_FILL_MODE_SOLID)
            .SetDepthStencil(true, true)
            .SetPrimitiveTopology(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE)
            .SetRenderTargetFormats(GBufferManager::kRenderTargetFormats,
                static_cast<UINT>(std::size(GBufferManager::kRenderTargetFormats)));
        if (!builder.BuildGBuffer(device, program->GetVS(), program->GetPS(), rootSignature_->GetRootSignature())) {
            log.Logf(LogLevel::Error, LogCategory::Graphics, "地形の PSO を作れません");
            return false;
        }
        pipelineState_ = pipelineStates_->GetPipelineState();

        // 真ん中の格子と、内側の段が描くマスを抜いた輪
        ModelData grid;
        NestedGridMesh::AppendGrid(grid, kGridCells, 0.0f, 0, 0);
        for (uint32_t ring = 1; ring <= kRingCount; ++ring) {
            NestedGridMesh::AppendGrid(grid, kGridCells, static_cast<float>(ring), kHoleBegin, kHoleEnd);
        }
        std::vector<Vector4> gridCoords;
        gridCoords.reserve(grid.vertices.size());
        for (const VertexData& vertex : grid.vertices) {
            gridCoords.push_back(vertex.animData);
        }
        vertexBuffer_ = ResourceFactory::CreateStaticBuffer<Vector4>(device, gridCoords);
        indexBuffer_ = ResourceFactory::CreateStaticBuffer<int32_t>(device, grid.indices);
        if (!vertexBuffer_ || !indexBuffer_) {
            return false;
        }
        vertexBufferView_.BufferLocation = vertexBuffer_->GetGPUVirtualAddress();
        vertexBufferView_.SizeInBytes = static_cast<UINT>(gridCoords.size() * sizeof(Vector4));
        vertexBufferView_.StrideInBytes = static_cast<UINT>(sizeof(Vector4));
        indexBufferView_.BufferLocation = indexBuffer_->GetGPUVirtualAddress();
        indexBufferView_.SizeInBytes = static_cast<UINT>(grid.indices.size() * sizeof(int32_t));
        indexBufferView_.Format = DXGI_FORMAT_R32_UINT;
        indexCount_ = static_cast<uint32_t>(grid.indices.size());

        log.Logf(LogLevel::Info, LogCategory::Graphics, "地形の格子を作りました（頂点 {}・三角形 {}）",
            gridCoords.size(), indexCount_ / 3);
        return true;
    }

    void TerrainRenderPipeline::Bind(ID3D12GraphicsCommandList* cmdList) const
    {
        cmdList->SetGraphicsRootSignature(rootSignature_->GetRootSignature());
        cmdList->SetPipelineState(pipelineState_);
        cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmdList->IASetVertexBuffers(0, 1, &vertexBufferView_);
        cmdList->IASetIndexBuffer(&indexBufferView_);
    }
}
