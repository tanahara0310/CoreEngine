#include "pch.h"
#include "Upscaler.h"

#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Math/IntegerMath.h"

#include <iterator>

namespace CoreEngine
{
    namespace
    {
        constexpr uint32_t kGroupSize = 8; ///< UpscaleStretch.CS.hlsl の numthreads と同じ値

        namespace StretchBind {
            enum Slot : size_t { gInput, gOutput, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "gInput",  ShaderBindingType::SRV, BindingUsage::Required },
                { "gOutput", ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        /// @brief まわりの 4 画素を混ぜて読むサンプラー（画面の外は端の画素になる）
        SamplerConfig MakeLinearClampSampler()
        {
            SamplerConfig config;
            config.filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            config.addressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            config.addressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            config.addressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            return config;
        }
    }

    bool Upscaler::Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms)
    {
        if (!graphics || !shaderPrograms) {
            return false;
        }
        RootSignatureConfig config;
        config.ConfigureSampler("gLinearClamp", MakeLinearClampSampler());
        isInitialized_ = stretchPass_.Create(graphics->GetDevice(), *shaderPrograms,
            L"Engine/Assets/Shaders/Upscaling/UpscaleStretch.CS.hlsl", "UpscaleStretch", config,
            StretchBind::kDecls, StretchBind::Count);
        return isInitialized_;
    }

    void Upscaler::Execute(ID3D12GraphicsCommandList* cmdList, const Input& input)
    {
        stretchPass_.Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = stretchPass_.bindings;
        binder.Set(table[StretchBind::gInput], input.color);
        binder.Set(table[StretchBind::gOutput], input.output);
        binder.ValidateBeforeDraw(table);
        cmdList->Dispatch(DivRoundUp(input.outputWidth, kGroupSize), DivRoundUp(input.outputHeight, kGroupSize), 1);
    }
}
