#include "pch.h"
#include "RainRippleMap.h"

#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UavTexture.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/Rain/RainGpuTypes.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Math/IntegerMath.h"

namespace CoreEngine
{
    namespace
    {
        constexpr uint32_t kResolution = 256; ///< Include/Rain/RainRippleCommon.hlsli と同じ値
        constexpr uint32_t kGroupSize = 8;    ///< 1 グループが受け持つテクセルの 1 辺（RainRipple.CS.hlsl と同じ値）

        namespace RippleBind {
            enum Slot : size_t { RainRippleConstants, gRippleSlopes, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "RainRippleConstants", ShaderBindingType::CBV, BindingUsage::Required },
                { "gRippleSlopes",       ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }
    }

    bool RainRippleMap::Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms)
    {
        graphics_ = graphics;
        return pass_.Create(graphics_->GetDevice(), *shaderPrograms, L"Engine/Assets/Shaders/Rain/RainRipple.CS.hlsl",
                "RainRipple", RootSignatureConfig{}, RippleBind::kDecls, RippleBind::Count)
            && UavTexture::Create(graphics_->GetDevice(), *graphics_->GetDescriptorAllocator(), slopes_,
                UavTexture::MakeDesc(kResolution, kResolution, 1, DXGI_FORMAT_R16G16_FLOAT),
                srv_, "RainRippleSRV", uav_, "RainRippleUAV");
    }

    void RainRippleMap::Update(ID3D12GraphicsCommandList* cmdList, float time, float amount)
    {
        RainGpu::RippleConstants constants;
        constants.time = time;
        constants.amount = amount;

        Barrier::Transition(cmdList, slopes_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        pass_.Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = pass_.bindings;
        binder.Set(table[RippleBind::RainRippleConstants], graphics_->GetUploadRing().AllocateConstants(constants));
        binder.Set(table[RippleBind::gRippleSlopes], uav_.gpuHandle);
        binder.ValidateBeforeDraw(table);
        constexpr uint32_t kGroups = DivRoundUp(kResolution, kGroupSize);
        cmdList->Dispatch(kGroups, kGroups, 1);
        Barrier::Transition(cmdList, slopes_, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
}
