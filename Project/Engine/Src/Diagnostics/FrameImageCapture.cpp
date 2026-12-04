#include "pch.h"
#include "FrameImageCapture.h"

#ifdef CORE_EDITOR

#include "Graphics/PostEffect/Effect/PostEffectManager.h"
#include "Graphics/PostEffect/Effect/PostEffectNames.h"
#include "Graphics/PostEffect/FullScreen.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Debug/GpuProfileZone.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Utility/Profiler/ProfileZone.h"
#include "WinApp/WinApp.h"

#include <cstring>
#include <stdexcept>
#include <vector>

namespace CoreEngine
{
    namespace
    {
        /// @brief Tracy のパラメータの番号と名前
        constexpr uint32_t kParameterIndex = 0;
        constexpr const char* kParameterName = "画面写真を撮る";

        /// @brief 描き先と写しの形
        constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    }

    void FrameImageCapture::Initialize(GraphicsCore* graphics, PostEffectManager* postEffects)
    {
        graphics_ = graphics;
        postEffects_ = postEffects;
#if CORE_TRACY_ENABLED
        TracyParameterRegister(&FrameImageCapture::OnParameter, this);
        TracyParameterSetup(kParameterIndex, kParameterName, true, 0);
#endif
    }

    void FrameImageCapture::Finalize()
    {
        requested_.store(false, std::memory_order_relaxed);
        rtv_.Reset();
        if (graphics_ && target_) {
            graphics_->DeferRelease(Microsoft::WRL::ComPtr<ID3D12Resource>(target_.Get()));
        }
        target_.Release();
        for (Slot& slot : slots_) {
            if (graphics_ && slot.readback) {
                graphics_->DeferRelease(std::move(slot.readback));
            }
            slot = Slot{};
        }
        graphics_ = nullptr;
        postEffects_ = nullptr;
    }

    void FrameImageCapture::OnParameter(void* data, uint32_t index, int32_t value)
    {
        if (index == kParameterIndex && data) {
            static_cast<FrameImageCapture*>(data)->requested_.store(value != 0, std::memory_order_relaxed);
        }
    }

    bool FrameImageCapture::EnsureResources()
    {
        if (target_) {
            return true;
        }
        if (resourcesFailed_ || !graphics_ || !graphics_->GetDevice() || !graphics_->GetDescriptorAllocator()) {
            return false;
        }
        const Microsoft::WRL::ComPtr<ID3D12Device> device = graphics_->GetDevice();

        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = kWidth;
        desc.Height = kHeight;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = kFormat;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE clear{};
        clear.Format = kFormat;
        clear.Color[3] = 1.0f;

        UINT64 totalBytes = 0;
        device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint_, nullptr, nullptr, &totalBytes);
        try {
            target_.Reset(ResourceFactory::CreateTextureResource(device, desc, D3D12_RESOURCE_STATE_COPY_SOURCE, &clear),
                D3D12_RESOURCE_STATE_COPY_SOURCE);
            for (Slot& slot : slots_) {
                slot.readback = ResourceFactory::CreateBufferResource(device, static_cast<size_t>(totalBytes), D3D12_HEAP_TYPE_READBACK);
                slot.pending = false;
                if (!slot.readback) {
                    throw std::runtime_error("FrameImageCapture: readback");
                }
            }
            if (!target_) {
                throw std::runtime_error("FrameImageCapture: target");
            }
        } catch (const std::exception&) {
            target_.Release();
            for (Slot& slot : slots_) {
                slot = Slot{};
            }
            resourcesFailed_ = true;
            return false;
        }

        D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
        rtvDesc.Format = kFormat;
        rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        DescriptorAllocator& descriptors = *graphics_->GetDescriptorAllocator();
        rtv_ = UniqueDescriptor(descriptors, descriptors.CreateRTV(target_.Get(), rtvDesc, "FrameImageCapture"));
        return true;
    }

    void FrameImageCapture::SendCompleted(uint32_t frameIndex)
    {
        ++frameCounter_;
        if (!CORE_PROFILE_IS_CONNECTED()) {
            requested_.store(false, std::memory_order_relaxed);
        }
        if (frameIndex >= slots_.size()) {
            return;
        }
        Slot& slot = slots_[frameIndex];
        if (!slot.pending || !slot.readback) {
            return;
        }
        slot.pending = false;
        const uint64_t delay = frameCounter_ - slot.frame;
        if (delay > 255 || !CORE_PROFILE_IS_CONNECTED()) {
            return;
        }

        CORE_PROFILE_ZONE("FrameImageCapture::Send");
        const D3D12_RANGE readRange{ 0, static_cast<SIZE_T>(footprint_.Footprint.RowPitch) * kHeight };
        void* mapped = nullptr;
        if (FAILED(slot.readback->Map(0, &readRange, &mapped)) || !mapped) {
            return;
        }
        const uint32_t rowBytes = kWidth * 4;
        const uint8_t* source = static_cast<const uint8_t*>(mapped);
        std::vector<uint8_t> packed;
        if (footprint_.Footprint.RowPitch != rowBytes) {
            packed.resize(static_cast<size_t>(rowBytes) * kHeight);
            for (uint32_t y = 0; y < kHeight; ++y) {
                std::memcpy(packed.data() + static_cast<size_t>(y) * rowBytes,
                    source + static_cast<size_t>(y) * footprint_.Footprint.RowPitch, rowBytes);
            }
            source = packed.data();
        }
#if CORE_TRACY_ENABLED
        FrameImage(source, static_cast<uint16_t>(kWidth), static_cast<uint16_t>(kHeight), static_cast<uint8_t>(delay), false);
#endif
        const D3D12_RANGE written{ 0, 0 };
        slot.readback->Unmap(0, &written);
    }

    void FrameImageCapture::Record(ID3D12GraphicsCommandList* cmdList, uint32_t frameIndex)
    {
        if (!requested_.load(std::memory_order_relaxed) || !CORE_PROFILE_IS_CONNECTED() || !cmdList || !postEffects_
            || frameIndex >= slots_.size()) {
            return;
        }
        const D3D12_GPU_DESCRIPTOR_HANDLE source = postEffects_->GetFinalDisplayTextureHandle();
        FullScreen* const fullScreen = postEffects_->GetEffect<FullScreen>(PostEffectNames::FullScreen);
        if (source.ptr == 0 || !fullScreen || !EnsureResources()) {
            return;
        }

        CORE_PROFILE_ZONE("FrameImageCapture::Record");
        GpuProfileZone gpuZone(cmdList, "FrameImageCapture");

        Barrier::Transition(cmdList, target_, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv_.Cpu();
        cmdList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        constexpr float kClearColor[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        cmdList->ClearRenderTargetView(rtv, kClearColor, 0, nullptr);

        // 中身の縦横比を保ち、余白は黒のまま残す
        const float sourceAspect = WinApp::GetReferenceAspect();
        float drawWidth = static_cast<float>(kWidth);
        float drawHeight = drawWidth / sourceAspect;
        if (drawHeight > static_cast<float>(kHeight)) {
            drawHeight = static_cast<float>(kHeight);
            drawWidth = drawHeight * sourceAspect;
        }
        D3D12_VIEWPORT viewport{};
        viewport.TopLeftX = (static_cast<float>(kWidth) - drawWidth) * 0.5f;
        viewport.TopLeftY = (static_cast<float>(kHeight) - drawHeight) * 0.5f;
        viewport.Width = drawWidth;
        viewport.Height = drawHeight;
        viewport.MaxDepth = 1.0f;
        cmdList->RSSetViewports(1, &viewport);
        const D3D12_RECT scissor{ 0, 0, static_cast<LONG>(kWidth), static_cast<LONG>(kHeight) };
        cmdList->RSSetScissorRects(1, &scissor);
        fullScreen->DrawToBackBuffer(source);

        Barrier::Transition(cmdList, target_, D3D12_RESOURCE_STATE_COPY_SOURCE);
        Slot& slot = slots_[frameIndex];
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = slot.readback.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        destination.PlacedFootprint = footprint_;
        D3D12_TEXTURE_COPY_LOCATION from{};
        from.pResource = target_.Get();
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        from.SubresourceIndex = 0;
        cmdList->CopyTextureRegion(&destination, 0, 0, 0, &from, nullptr);

        slot.frame = frameCounter_;
        slot.pending = true;
    }
}

#endif // CORE_EDITOR
