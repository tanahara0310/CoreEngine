#include "pch.h"
#include "TwoSidedPipelineStates.h"

#include <utility>

namespace CoreEngine
{
    void TwoSidedPipelineStates::Prepare(ID3D12Device* device, Microsoft::WRL::ComPtr<IDxcBlob> vertexShader,
        Microsoft::WRL::ComPtr<IDxcBlob> pixelShader, ID3D12RootSignature* rootSignature,
        const std::string& debugName, const Configure& configure)
    {
        device_ = device;
        vertexShader_ = std::move(vertexShader);
        pixelShader_ = std::move(pixelShader);
        rootSignature_ = rootSignature;
        pipelineStates_.Clear();
        attempted_ = 0;
        built_ = 0;

        builder_.emplace(pipelineStates_.CreateBuilder());
        configure(*builder_);
        builder_->SetDebugName(debugName + "TwoSided");
        builder_->SetRasterizer(D3D12_CULL_MODE_NONE, D3D12_FILL_MODE_SOLID);
    }

    ID3D12PipelineState* TwoSidedPipelineStates::Get(BlendMode mode)
    {
        if (!builder_) {
            return nullptr;
        }
        const uint32_t bit = 1u << static_cast<uint32_t>(mode);
        if ((attempted_ & bit) == 0) {
            attempted_ |= bit;
            if (builder_->Build(device_, vertexShader_.Get(), pixelShader_.Get(), rootSignature_, { mode })) {
                built_ |= bit;
            }
        }
        return (built_ & bit) != 0 ? pipelineStates_.GetPipelineState(mode) : nullptr;
    }
}
