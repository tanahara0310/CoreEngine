#include "pch.h"
#include "FsrUpscaler.h"

#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Command/DeferredReleaseQueue.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UavTexture.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Shader/CBufferLayout.h"
#include "Math/IntegerMath.h"
#include "Utility/Logger/Logger.h"

#include <DirectXPackedVector.h>
#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstring>
#include <iterator>
#include <string_view>
#include <utility>

namespace CoreEngine
{
    namespace
    {
        constexpr uint32_t kGroupSize = 8;         ///< 画素ごとの工程の numthreads
        constexpr uint32_t kPyramidGroupSize = 64; ///< 縮小の工程が 1 組で見る画素の数
        constexpr uint32_t kSharpenGroupSize = 16; ///< くっきりさせる工程の numthreads
        constexpr uint32_t kMaxPyramidMips = 12;

        /// @brief ffx_fsr3upscaler_callbacks_hlsl.h の cbFSR3Upscaler
        struct FsrConstants {
            int32_t renderSize[2] = {};
            int32_t previousFrameRenderSize[2] = {};
            int32_t upscaleSize[2] = {};
            int32_t previousFrameUpscaleSize[2] = {};
            int32_t maxRenderSize[2] = {};
            int32_t maxUpscaleSize[2] = {};
            float deviceToViewDepth[4] = {};
            Vector2 jitterOffset{};
            Vector2 previousFrameJitterOffset{};
            Vector2 motionVectorScale{ 1.0f, 1.0f };
            Vector2 downscaleFactor{};
            Vector2 motionVectorJitterCancellation{};
            float tanHalfFOV = 1.0f; ///< 横の画角の半分の正接
            float jitterPhaseCount = 0.0f;
            float deltaTime = 0.0f;
            float deltaPreExposure = 1.0f;
            float viewSpaceToMetersFactor = 1.0f;
            float frameIndex = 0.0f;
            float velocityFactor = 1.0f;
            float reactivenessScale = 1.0f;
            float shadingChangeScale = 1.0f;
            float accumulationAddedPerFrame = 1.0f / 3.0f;
            float minDisocclusionAccumulation = -1.0f / 3.0f;
            float padding[3] = {};
        };
        constexpr Cb::Field kFsrConstantsFields[] = {
            CB_FIELD(FsrConstants, renderSize), CB_FIELD(FsrConstants, previousFrameRenderSize),
            CB_FIELD(FsrConstants, upscaleSize), CB_FIELD(FsrConstants, previousFrameUpscaleSize),
            CB_FIELD(FsrConstants, maxRenderSize), CB_FIELD(FsrConstants, maxUpscaleSize),
            CB_FIELD(FsrConstants, deviceToViewDepth), CB_FIELD(FsrConstants, jitterOffset),
            CB_FIELD(FsrConstants, previousFrameJitterOffset), CB_FIELD(FsrConstants, motionVectorScale),
            CB_FIELD(FsrConstants, downscaleFactor), CB_FIELD(FsrConstants, motionVectorJitterCancellation),
            CB_FIELD(FsrConstants, tanHalfFOV), CB_FIELD(FsrConstants, jitterPhaseCount),
            CB_FIELD(FsrConstants, deltaTime), CB_FIELD(FsrConstants, deltaPreExposure),
            CB_FIELD(FsrConstants, viewSpaceToMetersFactor), CB_FIELD(FsrConstants, frameIndex),
            CB_FIELD(FsrConstants, velocityFactor), CB_FIELD(FsrConstants, reactivenessScale),
            CB_FIELD(FsrConstants, shadingChangeScale), CB_FIELD(FsrConstants, accumulationAddedPerFrame),
            CB_FIELD(FsrConstants, minDisocclusionAccumulation), CB_FIELD(FsrConstants, padding),
        };
        CB_VERIFY_LAYOUT(FsrConstants, kFsrConstantsFields);

        /// @brief ffx_fsr3upscaler_callbacks_hlsl.h の cbSPD
        struct SpdConstants {
            uint32_t mipCount = 0;
            uint32_t groupCount = 0;
            uint32_t groupOffset[2] = {};
            uint32_t renderSize[2] = {};
            uint32_t padding[2] = {};
        };
        constexpr Cb::Field kSpdConstantsFields[] = {
            CB_FIELD(SpdConstants, mipCount), CB_FIELD(SpdConstants, groupCount),
            CB_FIELD(SpdConstants, groupOffset), CB_FIELD(SpdConstants, renderSize),
            CB_FIELD(SpdConstants, padding),
        };
        CB_VERIFY_LAYOUT(SpdConstants, kSpdConstantsFields);

        /// @brief ffx_fsr3upscaler_callbacks_hlsl.h の cbRCAS
        struct SharpenConstants {
            uint32_t config[4] = {};
        };

        struct PassDesc {
            const wchar_t* path;
            const char* label;
            const ShaderBindingDecl* decls;
            size_t count;
        };

        constexpr ShaderBindingDecl Cbv(const char* name) { return { name, ShaderBindingType::CBV, BindingUsage::Required }; }
        constexpr ShaderBindingDecl Srv(const char* name) { return { name, ShaderBindingType::SRV, BindingUsage::Required }; }
        constexpr ShaderBindingDecl Uav(const char* name) { return { name, ShaderBindingType::UAV, BindingUsage::Required }; }

        constexpr ShaderBindingDecl kPrepareInputs[] = {
            Cbv("cbFSR3Upscaler"), Srv("r_input_depth"), Srv("r_input_color_jittered"), Srv("r_input_motion_vectors"),
            Uav("rw_farthest_depth"), Uav("rw_current_luma"), Uav("rw_reconstructed_previous_nearest_depth"),
            Uav("rw_dilated_depth"), Uav("rw_dilated_motion_vectors"),
        };
        constexpr ShaderBindingDecl kLumaPyramid[] = {
            Cbv("cbFSR3Upscaler"), Cbv("cbSPD"), Srv("r_farthest_depth"), Srv("r_current_luma"),
            Uav("rw_farthest_depth_mip1"), Uav("rw_frame_info"), Uav("rw_spd_mip5"), Uav("rw_spd_global_atomic"),
        };
        constexpr ShaderBindingDecl kShadingChangePyramid[] = {
            Cbv("cbFSR3Upscaler"), Cbv("cbSPD"), Srv("r_current_luma"), Srv("r_previous_luma"),
            Srv("r_dilated_motion_vectors"), Srv("r_input_exposure"),
            Uav("rw_spd_mip0"), Uav("rw_spd_mip1"), Uav("rw_spd_mip2"), Uav("rw_spd_mip3"), Uav("rw_spd_mip4"),
            Uav("rw_spd_mip5"), Uav("rw_spd_global_atomic"),
        };
        constexpr ShaderBindingDecl kShadingChange[] = {
            Cbv("cbFSR3Upscaler"), Srv("r_spd_mips"), Uav("rw_shading_change"),
        };
        constexpr ShaderBindingDecl kPrepareReactivity[] = {
            Cbv("cbFSR3Upscaler"), Srv("r_reactive_mask"), Srv("r_transparency_and_composition_mask"),
            Srv("r_accumulation"), Srv("r_shading_change"), Srv("r_current_luma"),
            Srv("r_reconstructed_previous_nearest_depth"), Srv("r_dilated_motion_vectors"), Srv("r_dilated_depth"),
            Srv("r_input_exposure"),
            Uav("rw_accumulation"), Uav("rw_new_locks"), Uav("rw_dilated_reactive_masks"),
        };
        constexpr ShaderBindingDecl kLumaInstability[] = {
            Cbv("cbFSR3Upscaler"), Srv("r_luma_history"), Srv("r_current_luma"), Srv("r_dilated_motion_vectors"),
            Srv("r_input_exposure"), Srv("r_dilated_reactive_masks"),
            Uav("rw_luma_history"), Uav("rw_luma_instability"),
        };
        constexpr ShaderBindingDecl kAccumulate[] = {
            Cbv("cbFSR3Upscaler"), Srv("r_input_color_jittered"), Srv("r_internal_upscaled_color"),
            Srv("r_farthest_depth_mip1"), Srv("r_luma_instability"), Srv("r_dilated_motion_vectors"),
            Srv("r_input_exposure"), Srv("r_dilated_reactive_masks"),
            Uav("rw_internal_upscaled_color"), Uav("rw_new_locks"),
        };
        constexpr ShaderBindingDecl kSharpen[] = {
            Cbv("cbRCAS"), Srv("r_rcas_input"), Srv("r_input_exposure"), Uav("rw_upscaled_output"),
        };

        /// @brief 工程ごとのシェーダ（FsrUpscaler::Pass の順）
        constexpr PassDesc kPasses[] = {
            { L"Engine/Assets/Shaders/Upscaling/Fsr/FsrPrepareInputs.CS.hlsl", "FsrPrepareInputs",
                kPrepareInputs, std::size(kPrepareInputs) },
            { L"Engine/Assets/Shaders/Upscaling/Fsr/FsrLumaPyramid.CS.hlsl", "FsrLumaPyramid",
                kLumaPyramid, std::size(kLumaPyramid) },
            { L"Engine/Assets/Shaders/Upscaling/Fsr/FsrShadingChangePyramid.CS.hlsl", "FsrShadingChangePyramid",
                kShadingChangePyramid, std::size(kShadingChangePyramid) },
            { L"Engine/Assets/Shaders/Upscaling/Fsr/FsrShadingChange.CS.hlsl", "FsrShadingChange",
                kShadingChange, std::size(kShadingChange) },
            { L"Engine/Assets/Shaders/Upscaling/Fsr/FsrPrepareReactivity.CS.hlsl", "FsrPrepareReactivity",
                kPrepareReactivity, std::size(kPrepareReactivity) },
            { L"Engine/Assets/Shaders/Upscaling/Fsr/FsrLumaInstability.CS.hlsl", "FsrLumaInstability",
                kLumaInstability, std::size(kLumaInstability) },
            { L"Engine/Assets/Shaders/Upscaling/Fsr/FsrAccumulate.CS.hlsl", "FsrAccumulate",
                kAccumulate, std::size(kAccumulate) },
            { L"Engine/Assets/Shaders/Upscaling/Fsr/FsrSharpen.CS.hlsl", "FsrSharpen",
                kSharpen, std::size(kSharpen) },
        };

        SamplerConfig MakeClampSampler(D3D12_FILTER filter)
        {
            SamplerConfig config;
            config.filter = filter;
            config.addressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            config.addressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            config.addressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            return config;
        }

        /// @brief くっきりさせる強さ（0〜1）を、シェーダへ渡す値へ直す
        SharpenConstants MakeSharpenConstants(float sharpness)
        {
            // シェーダの強さは、2 で割る回数で表す（0 = 最強）
            const float scale = std::exp2(-(2.0f - 2.0f * std::clamp(sharpness, 0.0f, 1.0f)));
            const uint32_t half = DirectX::PackedVector::XMConvertFloatToHalf(scale);
            SharpenConstants constants;
            constants.config[0] = std::bit_cast<uint32_t>(scale);
            constants.config[1] = half | (half << 16);
            return constants;
        }
    }

    bool FsrUpscaler::Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms)
    {
        static_assert(std::size(kPasses) == PassCount, "kPasses と Pass の並びがずれている");
        if (!graphics || !shaderPrograms) {
            return false;
        }
        graphics_ = graphics;
        ID3D12Device* const device = graphics->GetDevice();

        RootSignatureConfig config;
        config.ConfigureSampler("s_LinearClamp", MakeClampSampler(D3D12_FILTER_MIN_MAG_MIP_LINEAR));
        config.ConfigureSampler("s_PointClamp", MakeClampSampler(D3D12_FILTER_MIN_MAG_MIP_POINT));
        for (size_t i = 0; i < PassCount; ++i) {
            const PassDesc& pass = kPasses[i];
            if (!passes_[i].Create(device, *shaderPrograms, pass.path, pass.label, config, pass.decls, pass.count)) {
                return false;
            }
        }

        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heapDesc.NumDescriptors = static_cast<UINT>(ImageCount);
        if (FAILED(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&clearHeap_)))) {
            return false;
        }
        clearHandleSize_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        isInitialized_ = true;
        return true;
    }

    bool FsrUpscaler::CreateImage(
        Image image, const char* name, DXGI_FORMAT format, uint32_t width, uint32_t height, uint32_t mipLevels)
    {
        Texture& texture = images_[image];
        const D3D12_RESOURCE_DESC desc = UavTexture::MakeDesc((std::max)(width, 1u), (std::max)(height, 1u), 1, format,
            mipLevels);
        const std::string label = std::string("Fsr") + name;
        if (!UavTexture::Create(graphics_->GetDevice(), *graphics_->GetDescriptorAllocator(), texture.resource, desc,
                texture.srv, label + "SRV", texture.uav, label + "UAV")) {
            return false;
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
        UavTexture::MakeViewDescs(desc, srvDesc, uavDesc);
        D3D12_CPU_DESCRIPTOR_HANDLE handle = clearHeap_->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += static_cast<SIZE_T>(image) * clearHandleSize_;
        graphics_->GetDevice()->CreateUnorderedAccessView(texture.resource.Get(), nullptr, &uavDesc, handle);
        return true;
    }

    bool FsrUpscaler::EnsureTextures(const Input& input)
    {
        if (images_[SpdMips].resource.Get() && renderWidth_ == input.renderWidth
            && renderHeight_ == input.renderHeight && outputWidth_ == input.outputWidth
            && outputHeight_ == input.outputHeight) {
            return true;
        }
        ReleaseTextures();

        const uint32_t width = input.renderWidth;
        const uint32_t height = input.renderHeight;
        const uint32_t halfWidth = width / 2;
        const uint32_t halfHeight = height / 2;
        const uint32_t mipCount = UavTexture::ClampMipLevels((std::max)(halfWidth, halfHeight), kMaxPyramidMips);
        if (mipCount < kSpdMipCount) {
            return false;
        }
        const bool isCreated = CreateImage(Accumulation0, "Accumulation0", DXGI_FORMAT_R8_UNORM, width, height)
            && CreateImage(Accumulation1, "Accumulation1", DXGI_FORMAT_R8_UNORM, width, height)
            && CreateImage(Luma0, "Luma0", DXGI_FORMAT_R16_FLOAT, width, height)
            && CreateImage(Luma1, "Luma1", DXGI_FORMAT_R16_FLOAT, width, height)
            && CreateImage(LumaHistory0, "LumaHistory0", DXGI_FORMAT_R16G16B16A16_FLOAT, width, height)
            && CreateImage(LumaHistory1, "LumaHistory1", DXGI_FORMAT_R16G16B16A16_FLOAT, width, height)
            && CreateImage(Upscaled0, "Upscaled0", DXGI_FORMAT_R16G16B16A16_FLOAT, input.outputWidth, input.outputHeight)
            && CreateImage(Upscaled1, "Upscaled1", DXGI_FORMAT_R16G16B16A16_FLOAT, input.outputWidth, input.outputHeight)
            && CreateImage(Intermediate, "Intermediate", DXGI_FORMAT_R16_FLOAT, width, height)
            && CreateImage(DilatedReactiveMasks, "DilatedReactiveMasks", DXGI_FORMAT_R8G8B8A8_UNORM, width, height)
            && CreateImage(DilatedDepth, "DilatedDepth", DXGI_FORMAT_R32_FLOAT, width, height)
            && CreateImage(DilatedMotionVectors, "DilatedMotionVectors", DXGI_FORMAT_R16G16_FLOAT, width, height)
            && CreateImage(ReconstructedDepth, "ReconstructedDepth", DXGI_FORMAT_R32_UINT, width, height)
            && CreateImage(ShadingChangeMask, "ShadingChangeMask", DXGI_FORMAT_R8_UNORM, halfWidth, halfHeight)
            && CreateImage(SpdMips, "SpdMips", DXGI_FORMAT_R16G16_FLOAT, halfWidth, halfHeight, mipCount)
            && CreateImage(FarthestDepthMip1, "FarthestDepthMip1", DXGI_FORMAT_R16_FLOAT, halfWidth, halfHeight)
            && CreateImage(NewLocks, "NewLocks", DXGI_FORMAT_R8_UNORM, input.outputWidth, input.outputHeight)
            && CreateImage(SpdAtomic, "SpdAtomic", DXGI_FORMAT_R32_UINT, 1, 1)
            && CreateImage(FrameInfo, "FrameInfo", DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 1)
            && CreateImage(NoReactivity, "NoReactivity", DXGI_FORMAT_R8_UNORM, 1, 1);
        if (!isCreated) {
            ReleaseTextures();
            return false;
        }

        DescriptorAllocator& allocator = *graphics_->GetDescriptorAllocator();
        const D3D12_RESOURCE_DESC mipDesc = images_[SpdMips].resource.Get()->GetDesc();
        for (uint32_t mip = 0; mip < kSpdMipCount; ++mip) {
            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
            UavTexture::MakeViewDescs(mipDesc, srvDesc, uavDesc, mip);
            allocator.EnsureUAV(spdMipUavs_[mip], images_[SpdMips].resource.Get(), uavDesc, "FsrSpdMipUAV");
        }
        renderWidth_ = input.renderWidth;
        renderHeight_ = input.renderHeight;
        outputWidth_ = input.outputWidth;
        outputHeight_ = input.outputHeight;
        frameIndex_ = 0;
        return true;
    }

    void FsrUpscaler::ReleaseTextures()
    {
        if (!images_[Accumulation0].resource.Get()) {
            return;
        }
        DescriptorAllocator& allocator = *graphics_->GetDescriptorAllocator();
        DeferredReleaseQueue& queue = graphics_->DeferredRelease();
        for (Texture& texture : images_) {
            queue.PushForCurrentFrame(Microsoft::WRL::ComPtr<ID3D12Resource>(texture.resource.Get()));
            queue.PushForCurrentFrame(allocator, texture.srv);
            queue.PushForCurrentFrame(allocator, texture.uav);
            texture = {};
        }
        for (DescriptorHandle& uav : spdMipUavs_) {
            queue.PushForCurrentFrame(allocator, uav);
        }
        renderWidth_ = 0;
    }

    void FsrUpscaler::Clear(ID3D12GraphicsCommandList* cmdList, Image image, const std::array<float, 4>& value)
    {
        Texture& texture = images_[image];
        Barrier::Transition(cmdList, texture.resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        D3D12_CPU_DESCRIPTOR_HANDLE handle = clearHeap_->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += static_cast<SIZE_T>(image) * clearHandleSize_;
        if (texture.resource.Get()->GetDesc().Format == DXGI_FORMAT_R32_UINT) {
            // 整数の絵には、小数のビットの並びをそのまま入れる
            std::array<UINT, 4> bits{};
            std::memcpy(bits.data(), value.data(), sizeof(bits));
            cmdList->ClearUnorderedAccessViewUint(
                texture.uav.gpuHandle, handle, texture.resource.Get(), bits.data(), 0, nullptr);
        } else {
            cmdList->ClearUnorderedAccessViewFloat(
                texture.uav.gpuHandle, handle, texture.resource.Get(), value.data(), 0, nullptr);
        }
        Barrier::UAV(cmdList, texture.resource);
    }

    void FsrUpscaler::Run(ID3D12GraphicsCommandList* cmdList, Pass pass,
        std::initializer_list<std::pair<const char*, Image>> reads,
        std::initializer_list<std::pair<const char*, Image>> writes,
        std::initializer_list<Bound> others, uint32_t groupsX, uint32_t groupsY)
    {
        const PassDesc& desc = kPasses[pass];
        ComputePass& compute = passes_[pass];
        const auto bindingOf = [&](const char* name) {
            const auto it = std::find_if(desc.decls, desc.decls + desc.count,
                [name](const ShaderBindingDecl& decl) { return std::string_view(decl.name) == name; });
            assert(it != desc.decls + desc.count);
            return compute.bindings[static_cast<size_t>(it - desc.decls)];
        };

        BarrierBatch barriers(cmdList);
        for (const auto& [name, image] : reads) {
            barriers.Transition(images_[image].resource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        for (const auto& [name, image] : writes) {
            GpuResource& resource = images_[image].resource;
            barriers.Transition(resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            barriers.UAV(resource);
        }
        barriers.Flush();

        compute.Bind(cmdList);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Compute);
        for (size_t i = 0; i < desc.count; ++i) {
            if (desc.decls[i].type != ShaderBindingType::CBV) {
                continue;
            }
            const std::string_view name = desc.decls[i].name;
            binder.Set(compute.bindings[i],
                name == "cbSPD" ? spdConstants_ : name == "cbRCAS" ? sharpenConstants_ : constants_);
        }
        for (const auto& [name, image] : reads) {
            binder.Set(bindingOf(name), images_[image].srv.gpuHandle);
        }
        for (const auto& [name, image] : writes) {
            binder.Set(bindingOf(name), images_[image].uav.gpuHandle);
        }
        for (const Bound& other : others) {
            binder.Set(bindingOf(other.name), other.handle);
        }
        binder.ValidateBeforeDraw(compute.bindings);
        cmdList->Dispatch(groupsX, groupsY, 1);
    }

    bool FsrUpscaler::Execute(ID3D12GraphicsCommandList* cmdList, const Input& input)
    {
        if (!isInitialized_ || input.color.ptr == 0 || input.depth.ptr == 0 || input.motion.ptr == 0
            || input.exposure.ptr == 0 || input.output.ptr == 0 || !EnsureTextures(input)) {
            return false;
        }
        const bool isReset = input.isHistoryLost || frameIndex_ == 0;
        if (isReset) {
            frameIndex_ = 0;
            isOddFrame_ = false;
        }
        const auto pick = [this](Image first, bool isCurrent) {
            return static_cast<Image>(first + ((isOddFrame_ == isCurrent) ? 1 : 0));
        };
        const Image accumulation = pick(Accumulation0, true);
        const Image previousAccumulation = pick(Accumulation0, false);
        const Image luma = pick(Luma0, true);
        const Image previousLuma = pick(Luma0, false);
        const Image lumaHistory = pick(LumaHistory0, true);
        const Image previousLumaHistory = pick(LumaHistory0, false);
        const Image upscaled = pick(Upscaled0, true);
        const Image previousUpscaled = pick(Upscaled0, false);

        const uint32_t width = input.renderWidth;
        const uint32_t height = input.renderHeight;
        const float upscaleRatio = static_cast<float>(input.outputWidth) / static_cast<float>(width);

        FsrConstants constants;
        const auto setSize = [](int32_t(&size)[2], uint32_t x, uint32_t y) {
            size[0] = static_cast<int32_t>(x);
            size[1] = static_cast<int32_t>(y);
        };
        setSize(constants.renderSize, width, height);
        setSize(constants.previousFrameRenderSize, width, height);
        setSize(constants.maxRenderSize, width, height);
        setSize(constants.upscaleSize, input.outputWidth, input.outputHeight);
        setSize(constants.previousFrameUpscaleSize, input.outputWidth, input.outputHeight);
        setSize(constants.maxUpscaleSize, input.outputWidth, input.outputHeight);
        const float depthRange = input.farZ / (input.nearZ - input.farZ);
        constants.deviceToViewDepth[0] = -depthRange;
        constants.deviceToViewDepth[1] = depthRange * input.nearZ;
        constants.deviceToViewDepth[2] = 1.0f / input.projectionScale.x;
        constants.deviceToViewDepth[3] = 1.0f / input.projectionScale.y;
        constants.jitterOffset = input.jitterPixels;
        constants.previousFrameJitterOffset = isReset ? input.jitterPixels : previousJitter_;
        constants.downscaleFactor = { static_cast<float>(width) / static_cast<float>(input.outputWidth),
            static_cast<float>(height) / static_cast<float>(input.outputHeight) };
        constants.tanHalfFOV = 1.0f / input.projectionScale.x;
        constants.jitterPhaseCount = std::floor(8.0f * upscaleRatio * upscaleRatio);
        constants.deltaTime = std::clamp(input.deltaTime, 0.0f, 1.0f);
        constants.frameIndex = static_cast<float>(frameIndex_);

        const uint32_t pyramidX = DivRoundUp(width, kPyramidGroupSize);
        const uint32_t pyramidY = DivRoundUp(height, kPyramidGroupSize);
        SpdConstants spd;
        spd.groupCount = pyramidX * pyramidY;
        spd.mipCount = (std::min)(
            static_cast<uint32_t>(std::log2(static_cast<float>((std::max)(width, height)))), kMaxPyramidMips);
        spd.renderSize[0] = width;
        spd.renderSize[1] = height;

        UploadRing& ring = graphics_->GetUploadRing();
        constants_ = ring.AllocateConstants(constants);
        spdConstants_ = ring.AllocateConstants(spd);
        sharpenConstants_ = ring.AllocateConstants(MakeSharpenConstants(input.sharpness));

        if (isReset) {
            Clear(cmdList, previousAccumulation, { 0.0f, 0.0f, 0.0f, 0.0f });
            Clear(cmdList, previousLuma, { 0.0f, 0.0f, 0.0f, 0.0f });
            Clear(cmdList, previousLumaHistory, { 0.0f, 0.0f, 0.0f, 0.0f });
            Clear(cmdList, previousUpscaled, { 0.0f, 0.0f, 0.0f, 0.0f });
            Clear(cmdList, SpdMips, { 0.0f, 0.0f, 0.0f, 0.0f });
            Clear(cmdList, NoReactivity, { 0.0f, 0.0f, 0.0f, 0.0f });
            Clear(cmdList, FrameInfo, { -1.0f, 1.0f, 0.0f, 0.0f });
        }
        Clear(cmdList, ReconstructedDepth, { 1.0f, 1.0f, 1.0f, 1.0f });
        Clear(cmdList, SpdAtomic, { 0.0f, 0.0f, 0.0f, 0.0f });
        Clear(cmdList, NewLocks, { 0.0f, 0.0f, 0.0f, 0.0f });

        const uint32_t renderX = DivRoundUp(width, kGroupSize);
        const uint32_t renderY = DivRoundUp(height, kGroupSize);
        const uint32_t outputX = DivRoundUp(input.outputWidth, kGroupSize);
        const uint32_t outputY = DivRoundUp(input.outputHeight, kGroupSize);

        Run(cmdList, PrepareInputs, {},
            { { "rw_farthest_depth", Intermediate }, { "rw_current_luma", luma },
                { "rw_reconstructed_previous_nearest_depth", ReconstructedDepth }, { "rw_dilated_depth", DilatedDepth },
                { "rw_dilated_motion_vectors", DilatedMotionVectors } },
            { { "r_input_depth", input.depth }, { "r_input_color_jittered", input.color },
                { "r_input_motion_vectors", input.motion } },
            renderX, renderY);
        Barrier::Transition(cmdList, images_[SpdMips].resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        Run(cmdList, LumaPyramid, { { "r_farthest_depth", Intermediate }, { "r_current_luma", luma } },
            { { "rw_farthest_depth_mip1", FarthestDepthMip1 }, { "rw_frame_info", FrameInfo },
                { "rw_spd_global_atomic", SpdAtomic } },
            { { "rw_spd_mip5", spdMipUavs_[5].gpuHandle } }, pyramidX, pyramidY);
        Barrier::UAV(cmdList, images_[SpdMips].resource);
        Run(cmdList, ShadingChangePyramid,
            { { "r_current_luma", luma }, { "r_previous_luma", previousLuma },
                { "r_dilated_motion_vectors", DilatedMotionVectors } },
            { { "rw_spd_global_atomic", SpdAtomic } },
            { { "r_input_exposure", input.exposure }, { "rw_spd_mip0", spdMipUavs_[0].gpuHandle },
                { "rw_spd_mip1", spdMipUavs_[1].gpuHandle }, { "rw_spd_mip2", spdMipUavs_[2].gpuHandle },
                { "rw_spd_mip3", spdMipUavs_[3].gpuHandle }, { "rw_spd_mip4", spdMipUavs_[4].gpuHandle },
                { "rw_spd_mip5", spdMipUavs_[5].gpuHandle } },
            pyramidX, pyramidY);
        Run(cmdList, ShadingChange, { { "r_spd_mips", SpdMips } }, { { "rw_shading_change", ShadingChangeMask } }, {},
            DivRoundUp(width / 2, kGroupSize), DivRoundUp(height / 2, kGroupSize));
        Run(cmdList, PrepareReactivity,
            { { "r_reactive_mask", NoReactivity }, { "r_transparency_and_composition_mask", NoReactivity },
                { "r_accumulation", previousAccumulation }, { "r_shading_change", ShadingChangeMask },
                { "r_current_luma", luma }, { "r_reconstructed_previous_nearest_depth", ReconstructedDepth },
                { "r_dilated_motion_vectors", DilatedMotionVectors }, { "r_dilated_depth", DilatedDepth } },
            { { "rw_accumulation", accumulation }, { "rw_new_locks", NewLocks },
                { "rw_dilated_reactive_masks", DilatedReactiveMasks } },
            { { "r_input_exposure", input.exposure } }, renderX, renderY);
        Run(cmdList, LumaInstability,
            { { "r_luma_history", previousLumaHistory }, { "r_current_luma", luma },
                { "r_dilated_motion_vectors", DilatedMotionVectors },
                { "r_dilated_reactive_masks", DilatedReactiveMasks } },
            { { "rw_luma_history", lumaHistory }, { "rw_luma_instability", Intermediate } },
            { { "r_input_exposure", input.exposure } }, renderX, renderY);
        Run(cmdList, Accumulate,
            { { "r_internal_upscaled_color", previousUpscaled }, { "r_farthest_depth_mip1", FarthestDepthMip1 },
                { "r_luma_instability", Intermediate }, { "r_dilated_motion_vectors", DilatedMotionVectors },
                { "r_dilated_reactive_masks", DilatedReactiveMasks } },
            { { "rw_internal_upscaled_color", upscaled }, { "rw_new_locks", NewLocks } },
            { { "r_input_color_jittered", input.color }, { "r_input_exposure", input.exposure } }, outputX, outputY);
        Run(cmdList, Sharpen, { { "r_rcas_input", upscaled } }, {},
            { { "r_input_exposure", input.exposure }, { "rw_upscaled_output", input.output } },
            DivRoundUp(input.outputWidth, kSharpenGroupSize), DivRoundUp(input.outputHeight, kSharpenGroupSize));

        previousJitter_ = input.jitterPixels;
        isOddFrame_ = !isOddFrame_;
        ++frameIndex_;
        return true;
    }
}
