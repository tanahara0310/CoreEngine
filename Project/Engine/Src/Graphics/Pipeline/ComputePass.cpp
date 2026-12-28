#include "pch.h"
#include "ComputePass.h"

#include "Graphics/Pipeline/ComputePipelineUtil.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/Shader/ShaderProgram.h"
#include "Utility/Logger/Logger.h"

#include <exception>

namespace CoreEngine
{
    bool ComputePass::Create(ID3D12Device* device, ShaderProgramCache& cache, const wchar_t* shaderPath,
        const char* label, const RootSignatureConfig& config, const ShaderBindingDecl* decls, size_t declCount)
    {
        Logger& log = Logger::GetInstance();
        const ShaderProgram* const program = cache.GetOrCreateCompute(shaderPath, label, L"cs_6_6");
        if (!program) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline, "{}: シェーダーをコンパイルできませんでした", label);
            return false;
        }

        const auto buildResult = rootSigMgr.Build(device, program->GetReflection(), config);
        if (!buildResult.success) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "{}: ルートシグネチャを作れませんでした: {}", label, buildResult.errorMessage);
            return false;
        }

        try {
            bindings = BindingTable::Resolve(program->GetReflection(), decls, declCount, label);
        }
        catch (const std::exception& e) {
            log.Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "{}: シェーダーの結線が宣言と合いません: {}", label, e.what());
            return false;
        }

        pipelineState = ComputePipelineUtil::Create(device, rootSigMgr.GetRootSignature(), program->GetCS(), label);
        return pipelineState != nullptr;
    }

    void ComputePass::Bind(ID3D12GraphicsCommandList* cmdList)
    {
        cmdList->SetComputeRootSignature(rootSigMgr.GetRootSignature());
        cmdList->SetPipelineState(pipelineState.Get());
    }

    Microsoft::WRL::ComPtr<ID3D12CommandSignature> CreateDispatchSignature(ID3D12Device* device)
    {
        D3D12_INDIRECT_ARGUMENT_DESC argument{};
        argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
        D3D12_COMMAND_SIGNATURE_DESC desc{};
        desc.ByteStride = sizeof(D3D12_DISPATCH_ARGUMENTS);
        desc.NumArgumentDescs = 1;
        desc.pArgumentDescs = &argument;
        Microsoft::WRL::ComPtr<ID3D12CommandSignature> signature;
        if (FAILED(device->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&signature)))) {
            Logger::GetInstance().Errorf(LogCategory::Graphics, LogSubCategory::Pipeline,
                "ComputePass: 間接ディスパッチの署名を作れませんでした");
        }
        return signature;
    }
}
