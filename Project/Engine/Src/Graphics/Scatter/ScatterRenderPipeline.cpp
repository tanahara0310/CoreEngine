#include "pch.h"
#include "ScatterRenderPipeline.h"

#include "Graphics/Pipeline/ComputePipelineUtil.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Command/DeferredReleaseQueue.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Shader/ShaderProgram.h"
#include "Math/IntegerMath.h"
#include "Utility/Logger/Logger.h"

namespace CoreEngine
{
    namespace
    {
        constexpr uint32_t kGroupSize = 64;

        std::weak_ptr<ScatterRenderPipeline>& SharedPipeline()
        {
            static std::weak_ptr<ScatterRenderPipeline> shared;
            return shared;
        }
    }

    std::shared_ptr<ScatterRenderPipeline> ScatterRenderPipeline::Acquire(GraphicsCore& graphics, ShaderProgramCache& shaders)
    {
        if (std::shared_ptr<ScatterRenderPipeline> existing = SharedPipeline().lock()) {
            return existing;
        }
        std::shared_ptr<ScatterRenderPipeline> created(new ScatterRenderPipeline());
        if (!created->Initialize(graphics, shaders)) {
            return nullptr;
        }
        SharedPipeline() = created;
        return created;
    }

    ScatterRenderPipeline::~ScatterRenderPipeline()
    {
        if (!graphics_) {
            return;
        }
        // GPU が使い終えてから放す
        DeferredReleaseQueue& release = graphics_->DeferredRelease();
        for (Compute* compute : { &reset_, &count_, &args_, &write_ }) {
            release.PushForCurrentFrame(std::shared_ptr<void>(std::move(compute->rootSignature)));
            if (compute->pipelineState) {
                release.PushForCurrentFrame(std::shared_ptr<void>(compute->pipelineState.Detach(),
                    [](void* p) { static_cast<ID3D12PipelineState*>(p)->Release(); }));
            }
        }
        for (auto& [key, signature] : drawSignatures_) {
            if (signature) {
                release.PushForCurrentFrame(std::shared_ptr<void>(signature.Detach(),
                    [](void* p) { static_cast<ID3D12CommandSignature*>(p)->Release(); }));
            }
        }
    }

    bool ScatterRenderPipeline::Initialize(GraphicsCore& graphics, ShaderProgramCache& shaders)
    {
        graphics_ = &graphics;
        return BuildCompute(shaders, L"Engine/Assets/Shaders/Scatter/ScatterReset.CS.hlsl", "ScatterReset", reset_)
            && BuildCompute(shaders, L"Engine/Assets/Shaders/Scatter/ScatterCount.CS.hlsl", "ScatterCount", count_)
            && BuildCompute(shaders, L"Engine/Assets/Shaders/Scatter/ScatterArgs.CS.hlsl", "ScatterArgs", args_)
            && BuildCompute(shaders, L"Engine/Assets/Shaders/Scatter/ScatterWrite.CS.hlsl", "ScatterWrite", write_);
    }

    bool ScatterRenderPipeline::BuildCompute(ShaderProgramCache& shaders, const wchar_t* path, const char* name, Compute& out)
    {
        Logger& log = Logger::GetInstance();
        const ShaderProgram* const program = shaders.GetOrCreateCompute(path, name, L"cs_6_0");
        if (!program) {
            log.Logf(LogLevel::Error, LogCategory::Graphics, "大量配置の {} をコンパイルできません", name);
            return false;
        }

        // バッファはどれもルートで差す
        RootSignatureConfig config;
        config.SetFlags(D3D12_ROOT_SIGNATURE_FLAG_NONE);
        config.SetDefaultCBVStrategy(BindingStrategy::RootDescriptor);
        config.SetDefaultSRVStrategy(BindingStrategy::RootDescriptor);
        config.SetDefaultUAVStrategy(BindingStrategy::RootDescriptor);

        out.rootSignature = std::make_shared<RootSignatureManager>();
        const RootSignatureBuildResult result = out.rootSignature->Build(graphics_->GetDevice(), program->GetReflection(), config);
        if (!result.success) {
            log.Logf(LogLevel::Error, LogCategory::Graphics, "大量配置の {} のルートシグネチャを作れません: {}", name, result.errorMessage);
            return false;
        }
        out.pipelineState = ComputePipelineUtil::Create(
            graphics_->GetDevice(), out.rootSignature->GetRootSignature(), program->GetCS(), name);
        if (!out.pipelineState) {
            return false;
        }
        out.params = out.rootSignature->GetRootSlot("ScatterParams");
        out.instances = out.rootSignature->GetRootSlot("gInstances");
        out.types = out.rootSignature->GetRootSlot("gTypes");
        out.drawables = out.rootSignature->GetRootSlot("gDrawables");
        out.commands = out.rootSignature->GetRootSlot("gCommands");
        out.counts = out.rootSignature->GetRootSlot("gCounts");
        out.offsets = out.rootSignature->GetRootSlot("gOffsets");
        out.visible = out.rootSignature->GetRootSlot("gVisible");
        out.args = out.rootSignature->GetRootSlot("gArgs");
        out.matrices = out.rootSignature->GetRootSlot("gMatrices");
        return true;
    }

    void ScatterRenderPipeline::Bind(ID3D12GraphicsCommandList* cmdList, const Compute& compute, const DispatchInput& input) const
    {
        cmdList->SetComputeRootSignature(compute.rootSignature->GetRootSignature());
        cmdList->SetPipelineState(compute.pipelineState.Get());
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        binder.Set(compute.params, input.params);
        binder.Set(compute.instances, input.instances);
        binder.Set(compute.types, input.types);
        binder.Set(compute.drawables, input.drawables);
        binder.Set(compute.commands, input.commands);
        binder.Set(compute.counts, input.counts);
        binder.Set(compute.offsets, input.offsets);
        binder.Set(compute.visible, input.visible);
        binder.Set(compute.args, input.args);
        binder.Set(compute.matrices, input.matrices);
    }

    void ScatterRenderPipeline::Dispatch(ID3D12GraphicsCommandList* cmdList, const DispatchInput& input) const
    {
        Bind(cmdList, reset_, input);
        cmdList->Dispatch(DivRoundUp(input.bucketCount, kGroupSize), 1, 1);
        Barrier::UAVAll(cmdList);

        if (input.instanceCount > 0) {
            Bind(cmdList, count_, input);
            cmdList->Dispatch(DivRoundUp(input.instanceCount, kGroupSize), 1, 1);
            Barrier::UAVAll(cmdList);
        }

        Bind(cmdList, args_, input);
        cmdList->Dispatch(1, 1, 1);
        Barrier::UAVAll(cmdList);

        if (input.instanceCount > 0) {
            Bind(cmdList, write_, input);
            cmdList->Dispatch(DivRoundUp(input.instanceCount, kGroupSize), 1, 1);
            Barrier::UAVAll(cmdList);
        }
    }

    ID3D12CommandSignature* ScatterRenderPipeline::GetDrawSignature(ID3D12RootSignature* rootSignature, uint32_t matrixParameterIndex)
    {
        const auto key = std::make_pair(rootSignature, matrixParameterIndex);
        if (const auto it = drawSignatures_.find(key); it != drawSignatures_.end()) {
            return it->second.Get();
        }
        D3D12_INDIRECT_ARGUMENT_DESC arguments[2]{};
        arguments[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_SHADER_RESOURCE_VIEW;
        arguments[0].ShaderResourceView.RootParameterIndex = matrixParameterIndex;
        arguments[1].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;

        D3D12_COMMAND_SIGNATURE_DESC desc{};
        desc.ByteStride = kArgsStride;
        desc.NumArgumentDescs = static_cast<UINT>(std::size(arguments));
        desc.pArgumentDescs = arguments;

        Microsoft::WRL::ComPtr<ID3D12CommandSignature> signature;
        if (FAILED(graphics_->GetDevice()->CreateCommandSignature(&desc, rootSignature, IID_PPV_ARGS(&signature)))) {
            Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Graphics, "大量配置の間接描画の署名を作れません");
            drawSignatures_[key] = nullptr;
            return nullptr;
        }
        signature->SetName(L"ScatterDrawSignature");
        drawSignatures_[key] = signature;
        return signature.Get();
    }
}
