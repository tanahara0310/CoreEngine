#include "pch.h"
#include "RayReconstructionGuides.h"

#include "Camera/View/ViewInfo.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Command/DeferredReleaseQueue.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UavTexture.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Shader/CBufferLayout.h"
#include "Math/IntegerMath.h"

#include <iterator>

namespace CoreEngine
{
    namespace
    {
        constexpr uint32_t kGroupSize = 8; ///< RayReconstructionGuide.CS.hlsl の numthreads と同じ値

        /// @brief RayReconstructionGuide.CS.hlsl の GuideConstants
        struct GuideConstants {
            Matrix4x4 invViewProj{};
            Vector3 cameraPosition{};
            uint32_t hasReflection = 0;
        };
        constexpr Cb::Field kGuideConstantsFields[] = {
            CB_FIELD(GuideConstants, invViewProj), CB_FIELD(GuideConstants, cameraPosition),
            CB_FIELD(GuideConstants, hasReflection),
        };
        CB_VERIFY_LAYOUT(GuideConstants, kGuideConstantsFields);

        namespace GuideBind {
            enum Slot : size_t {
                GuideConstants, gAlbedo, gNormalRoughness, gEmissiveMetallic, gSceneDepth, gReflectionTrace,
                gDiffuseAlbedo, gSpecularAlbedo, gNormalRoughnessOutput, gSpecularDistance, Count
            };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "GuideConstants",         ShaderBindingType::CBV, BindingUsage::Required },
                { "gAlbedo",                ShaderBindingType::SRV, BindingUsage::Required },
                { "gNormalRoughness",       ShaderBindingType::SRV, BindingUsage::Required },
                { "gEmissiveMetallic",      ShaderBindingType::SRV, BindingUsage::Required },
                { "gSceneDepth",            ShaderBindingType::SRV, BindingUsage::Required },
                { "gReflectionTrace",       ShaderBindingType::SRV, BindingUsage::Required },
                { "gDiffuseAlbedo",         ShaderBindingType::UAV, BindingUsage::Required },
                { "gSpecularAlbedo",        ShaderBindingType::UAV, BindingUsage::Required },
                { "gNormalRoughnessOutput", ShaderBindingType::UAV, BindingUsage::Required },
                { "gSpecularDistance",      ShaderBindingType::UAV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }

        /// @brief 絵の形式と名前（Guide の並び）
        struct ImageDesc {
            DXGI_FORMAT format;
            const char* srvName;
            const char* uavName;
        };
        constexpr ImageDesc kImageDescs[] = {
            { DXGI_FORMAT_R11G11B10_FLOAT, "RayReconstructionDiffuseSRV", "RayReconstructionDiffuseUAV" },
            { DXGI_FORMAT_R11G11B10_FLOAT, "RayReconstructionSpecularSRV", "RayReconstructionSpecularUAV" },
            { DXGI_FORMAT_R16G16B16A16_FLOAT, "RayReconstructionNormalSRV", "RayReconstructionNormalUAV" },
            { DXGI_FORMAT_R16_FLOAT, "RayReconstructionDistanceSRV", "RayReconstructionDistanceUAV" },
        };
        static_assert(std::size(kImageDescs) == RayReconstructionGuides::GuideCount, "kImageDescs と Guide の並びがずれている");
    }

    bool RayReconstructionGuides::Initialize(GraphicsCore* graphics, ShaderProgramCache& shaderPrograms)
    {
        graphics_ = graphics;
        return pass_.Create(graphics->GetDevice(), shaderPrograms,
            L"Engine/Assets/Shaders/Upscaling/RayReconstructionGuide.CS.hlsl", "RayReconstructionGuide",
            RootSignatureConfig{}, GuideBind::kDecls, GuideBind::Count);
    }

    bool RayReconstructionGuides::EnsureTextures(uint32_t width, uint32_t height)
    {
        if (images_[0].resource.Get() && width_ == width && height_ == height) {
            return true;
        }
        ReleaseTextures();
        for (uint32_t i = 0; i < GuideCount; ++i) {
            Image& image = images_[i];
            const ImageDesc& desc = kImageDescs[i];
            if (!UavTexture::Create(graphics_->GetDevice(), *graphics_->GetDescriptorAllocator(), image.resource,
                    UavTexture::MakeDesc(width, height, 1, desc.format),
                    image.srv, desc.srvName, image.uav, desc.uavName)) {
                ReleaseTextures();
                return false;
            }
        }
        width_ = width;
        height_ = height;
        return true;
    }

    void RayReconstructionGuides::ReleaseTextures()
    {
        for (Image& image : images_) {
            if (!image.resource.Get()) {
                continue;
            }
            DescriptorAllocator& allocator = *graphics_->GetDescriptorAllocator();
            DeferredReleaseQueue& queue = graphics_->DeferredRelease();
            queue.PushForCurrentFrame(Microsoft::WRL::ComPtr<ID3D12Resource>(image.resource.Get()));
            queue.PushForCurrentFrame(allocator, image.srv);
            queue.PushForCurrentFrame(allocator, image.uav);
            image = {};
        }
        width_ = 0;
        height_ = 0;
    }

    void RayReconstructionGuides::Write(ID3D12GraphicsCommandList* cmdList, const Input& input)
    {
        {
            BarrierBatch batch(cmdList);
            for (Image& image : images_) {
                batch.Transition(image.resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
        }
        GuideConstants constants;
        constants.invViewProj = input.view->invViewProjection;
        constants.cameraPosition = input.view->position;
        constants.hasReflection = input.reflectionTrace.ptr != 0 ? 1u : 0u;

        pass_.Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        const BindingTable& table = pass_.bindings;
        binder.Set(table[GuideBind::GuideConstants], graphics_->GetUploadRing().AllocateConstants(constants));
        binder.Set(table[GuideBind::gAlbedo], input.albedo);
        binder.Set(table[GuideBind::gNormalRoughness], input.normalRoughness);
        binder.Set(table[GuideBind::gEmissiveMetallic], input.emissiveMetallic);
        binder.Set(table[GuideBind::gSceneDepth], input.depth);
        // 撃っていないフレームは読まないので、代わりの絵を差す
        binder.Set(table[GuideBind::gReflectionTrace],
            input.reflectionTrace.ptr != 0 ? input.reflectionTrace : input.albedo);
        binder.Set(table[GuideBind::gDiffuseAlbedo], images_[DiffuseAlbedo].uav.gpuHandle);
        binder.Set(table[GuideBind::gSpecularAlbedo], images_[SpecularAlbedo].uav.gpuHandle);
        binder.Set(table[GuideBind::gNormalRoughnessOutput], images_[NormalRoughness].uav.gpuHandle);
        binder.Set(table[GuideBind::gSpecularDistance], images_[SpecularDistance].uav.gpuHandle);
        binder.ValidateBeforeDraw(table);
        cmdList->Dispatch(DivRoundUp(width_, kGroupSize), DivRoundUp(height_, kGroupSize), 1);

        BarrierBatch batch(cmdList);
        for (Image& image : images_) {
            batch.Transition(image.resource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
    }
}
