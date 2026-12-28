#include "pch.h"
#include "Graphics/Render/GBuffer/GBufferManager.h"

#include <array>
#include <cassert>
#include <format>

#include "Graphics/Render/RenderTarget/SceneDepth.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Utility/Logger/Logger.h"

namespace
{
    using CoreEngine::GBufferManager;

    constexpr std::array<std::array<float, 4>, GBufferManager::kTargetCount> kGBufferClearColors = {
        std::array<float, 4>{ 0.0f, 0.0f, 0.0f, 1.0f },  // AlbedoAO
        std::array<float, 4>{ 0.0f, 0.0f, 1.0f, 1.0f },  // NormalRoughness
        std::array<float, 4>{ 0.0f, 0.0f, 0.0f, 0.0f },  // EmissiveMetallic
        std::array<float, 4>{ 0.0f, 0.0f, 0.0f, 0.0f },  // MotionVector
    };

    /// @brief 実体のフォーマット（sRGB は UAV を作れないので、型なしの実体に別々の型のビューを張る）
    DXGI_FORMAT ToResourceFormat(DXGI_FORMAT viewFormat)
    {
        return viewFormat == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? DXGI_FORMAT_R8G8B8A8_TYPELESS : viewFormat;
    }

    /// @brief UAV のフォーマット
    DXGI_FORMAT ToUavFormat(DXGI_FORMAT viewFormat)
    {
        return viewFormat == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? DXGI_FORMAT_R8G8B8A8_UNORM : viewFormat;
    }

    /// @brief ターゲット種別を PIX / デバッグレイヤー用の名前へ変換する
    const char* ToDebugName(GBufferManager::Target target)
    {
        switch (target) {
        case GBufferManager::Target::AlbedoAO:       return "GBuffer_AlbedoAO";
        case GBufferManager::Target::NormalRoughness:  return "GBuffer_NormalRoughness";
        case GBufferManager::Target::EmissiveMetallic: return "GBuffer_EmissiveMetallic";
        case GBufferManager::Target::MotionVector:      return "GBuffer_MotionVector";
        default:
            return "GBuffer_Unknown";
        }
    }
}

namespace CoreEngine
{
    // G-Buffer 一式を作る。フォーマットは kRenderTargetFormats 固定で、実行時には変えない
    void GBufferManager::Initialize(ID3D12Device* device, DescriptorAllocator* descriptorAllocator, int32_t width, int32_t height)
    {
        device_ = device;
        descriptorAllocator_ = descriptorAllocator;
        currentWidth_ = width;
        currentHeight_ = height;

        ValidateState();

        for (uint32_t i = 0; i < kTargetCount; ++i) {
            CreateOrResizeTarget(static_cast<Target>(i));
        }

        isInitialized_ = true;

#ifdef _DEBUG
        Logger::GetInstance().Logf(
            LogLevel::INFO,
            LogCategory::Graphics,
            "GBufferManager initialized ({}x{}, {} targets).",
            currentWidth_,
            currentHeight_,
            kTargetCount);
#endif
    }

    // 画面サイズが変わったら全ターゲットを作り直す（RTV / SRV も張り直す）
    void GBufferManager::Resize(int32_t width, int32_t height)
    {
        if (!isInitialized_ || width <= 0 || height <= 0) {
            return;
        }

        currentWidth_ = width;
        currentHeight_ = height;

        for (uint32_t i = 0; i < kTargetCount; ++i) {
            CreateOrResizeTarget(static_cast<Target>(i));
        }
    }

    void GBufferManager::BeginGeometryPass(
        ID3D12GraphicsCommandList* cmdList,
        SceneDepth* sceneDepth)
    {
        // 全ターゲットをクリアしてから、共有の深度と一緒に描画先として束ねる
        assert(cmdList);
        ValidateState();
        for (uint32_t i = 0; i < kTargetCount; ++i) {
            cmdList->ClearRenderTargetView(targets_[i].rtvHandle.cpuHandle, kGBufferClearColors[i].data(), 0, nullptr);
        }

        BindGeometryTargets(cmdList, sceneDepth);
    }

    void GBufferManager::BindGeometryTargets(
        ID3D12GraphicsCommandList* cmdList,
        SceneDepth* sceneDepth)
    {
        assert(cmdList);
        assert(sceneDepth);
        ValidateState();

        // 全 RT を一括で OMSetRenderTargets する。深度は共有 DSV を使う
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kTargetCount> rtvHandles{};
        for (uint32_t i = 0; i < kTargetCount; ++i) {
            rtvHandles[i] = targets_[i].rtvHandle.cpuHandle;
        }

        const D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = sceneDepth->GetDSVHandle();
        cmdList->OMSetRenderTargets(kTargetCount, rtvHandles.data(), FALSE, &dsvHandle);

        D3D12_VIEWPORT viewport{};
        viewport.Width = static_cast<float>(currentWidth_);
        viewport.Height = static_cast<float>(currentHeight_);
        viewport.TopLeftX = 0.0f;
        viewport.TopLeftY = 0.0f;
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;
        cmdList->RSSetViewports(1, &viewport);

        D3D12_RECT scissor{};
        scissor.left = 0;
        scissor.top = 0;
        scissor.right = currentWidth_;
        scissor.bottom = currentHeight_;
        cmdList->RSSetScissorRects(1, &scissor);

        // SRV ヒープはフレーム先頭で CommandContext が 1 回バインドする（個別バインドは不要）
    }

    ID3D12Resource* GBufferManager::GetResource(Target target) const
    {
        ValidateState();
        return targets_[ToIndex(target)].resource.Get();
    }

    D3D12_CPU_DESCRIPTOR_HANDLE GBufferManager::GetRTVHandle(Target target) const
    {
        ValidateState();
        return targets_[ToIndex(target)].rtvHandle.cpuHandle;
    }

    D3D12_GPU_DESCRIPTOR_HANDLE GBufferManager::GetSRVHandle(Target target) const
    {
        ValidateState();
        return targets_[ToIndex(target)].srvHandle.gpuHandle;
    }

    D3D12_GPU_DESCRIPTOR_HANDLE GBufferManager::GetUAVHandle(Target target) const
    {
        ValidateState();
        assert(HasUav(target));
        return targets_[ToIndex(target)].uavHandle.gpuHandle;
    }

    DXGI_FORMAT GBufferManager::GetFormat(Target target) const
    {
        return kRenderTargetFormats[ToIndex(target)];
    }

    const DXGI_FORMAT* GBufferManager::GetFormats() const
    {
        return kRenderTargetFormats;
    }

    GpuResource& GBufferManager::Resource(Target target)
    {
        ValidateState();
        return targets_[ToIndex(target)].resource;
    }

    void GBufferManager::CreateOrResizeTarget(Target target)
    {
        // フォーマットはターゲットごとに固定（kRenderTargetFormats）。
        // 既存があれば作り直しになるので、RTV / SRV も同じスロットへ張り直す
        ValidateState();

        const uint32_t index = ToIndex(target);
        auto& targetResource = targets_[index];

        D3D12_RESOURCE_DESC texDesc{};
        texDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        texDesc.Width = static_cast<UINT64>(currentWidth_);
        texDesc.Height = static_cast<UINT>(currentHeight_);
        texDesc.DepthOrArraySize = 1;
        texDesc.MipLevels = 1;
        texDesc.Format = HasUav(target) ? ToResourceFormat(kRenderTargetFormats[index]) : kRenderTargetFormats[index];
        texDesc.SampleDesc.Count = 1;
        texDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        texDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (HasUav(target)) {
            texDesc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        }

        D3D12_CLEAR_VALUE clearValue{};
        clearValue.Format = kRenderTargetFormats[index];
        for (size_t i = 0; i < 4; ++i) {
            clearValue.Color[i] = kGBufferClearColors[index][i];
        }

        targetResource.resource.Reset(
            ResourceFactory::CreateTextureResource(
                device_,
                texDesc,
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                &clearValue),
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

        CreateViews(targetResource, target, !targetResource.rtvHandle.IsValid());

#ifdef _DEBUG
        Logger::GetInstance().Logf(
            LogLevel::INFO,
            LogCategory::Graphics,
            "{} recreated ({}x{}, format={})",
            ToDebugName(target),
            currentWidth_,
            currentHeight_,
            static_cast<int>(texDesc.Format));
#endif
    }

    void GBufferManager::CreateViews(TargetResource& targetResource, Target target, bool createNewDescriptors)
    {
        assert(targetResource.resource);

        const uint32_t index = ToIndex(target);

        D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
        rtvDesc.Format = kRenderTargetFormats[index];
        rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;

        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = kRenderTargetFormats[index];
        srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Texture2D.MipLevels = 1;
        srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;

        if (HasUav(target)) {
            D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
            uavDesc.Format = ToUavFormat(kRenderTargetFormats[index]);
            uavDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            descriptorAllocator_->EnsureUAV(
                targetResource.uavHandle, targetResource.resource.Get(), uavDesc, ToDebugName(target));
        }

        if (createNewDescriptors) {
            targetResource.rtvHandle = descriptorAllocator_->CreateRTV(targetResource.resource.Get(), rtvDesc, ToDebugName(target));

            targetResource.srvHandle = descriptorAllocator_->CreateSRV(targetResource.resource.Get(), srvDesc, ToDebugName(target));
            return;
        }

        descriptorAllocator_->WriteRTV(targetResource.rtvHandle, targetResource.resource.Get(), rtvDesc);
        descriptorAllocator_->WriteSRV(targetResource.srvHandle, targetResource.resource.Get(), srvDesc);
    }

    void GBufferManager::ValidateState() const
    {
        assert(device_ != nullptr);
        assert(descriptorAllocator_ != nullptr);
        assert(currentWidth_ > 0);
        assert(currentHeight_ > 0);
    }

    uint32_t GBufferManager::ToIndex(Target target) const
    {
        const uint32_t index = static_cast<uint32_t>(target);
        assert(index < kTargetCount);
        return index;
    }
}
