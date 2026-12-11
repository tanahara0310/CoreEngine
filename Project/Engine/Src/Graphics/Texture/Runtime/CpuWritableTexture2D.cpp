#include "pch.h"
#include "CpuWritableTexture2D.h"

#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Command/DeferredReleaseQueue.h"
#include "Graphics/RHI/Command/UploadContext.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Utility/Logger/Logger.h"

#include <cstring>

namespace CoreEngine
{
    CpuWritableTexture2D::~CpuWritableTexture2D()
    {
        Release();
    }

    bool CpuWritableTexture2D::Ensure(GraphicsCore& graphics, uint32_t width, uint32_t height, DXGI_FORMAT format,
                                      DXGI_FORMAT srvFormat, uint32_t bytesPerTexel, const char* debugName)
    {
        const DXGI_FORMAT viewFormat = (srvFormat == DXGI_FORMAT_UNKNOWN) ? format : srvFormat;
        if (IsValid() && graphics_ == &graphics && width_ == width && height_ == height && format_ == format
            && srvFormat_ == viewFormat && bytesPerTexel_ == bytesPerTexel) {
            return false;
        }
        Release();

        ID3D12Device* const device = graphics.GetDevice();
        DescriptorAllocator* const descriptors = graphics.GetDescriptorAllocator();
        if (!device || !descriptors || width == 0 || height == 0 || bytesPerTexel == 0) {
            return false;
        }

        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = width;
        desc.Height = height;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = D3D12_RESOURCE_FLAG_NONE;
        Microsoft::WRL::ComPtr<ID3D12Resource> texture =
            ResourceFactory::CreateTextureResource(device, desc, D3D12_RESOURCE_STATE_COPY_DEST);
        if (!texture) {
            Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Graphics,
                "{} のテクスチャを作れません（{}x{}）", debugName ? debugName : "CpuWritableTexture2D", width, height);
            return false;
        }
        texture_.Reset(texture, D3D12_RESOURCE_STATE_COPY_DEST);

        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = viewFormat;
        srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Texture2D.MipLevels = 1;
        srv_ = UniqueDescriptor(*descriptors, descriptors->CreateSRV(texture_.Get(), srvDesc, debugName));

        graphics_ = &graphics;
        width_ = width;
        height_ = height;
        bytesPerTexel_ = bytesPerTexel;
        format_ = format;
        srvFormat_ = viewFormat;
        return true;
    }

    bool CpuWritableTexture2D::Upload(const void* source, size_t sourceRowBytes, uint32_t x, uint32_t y,
                                      uint32_t width, uint32_t height)
    {
        if (!IsValid() || !source || width == 0 || height == 0 || x + width > width_ || y + height > height_) {
            return false;
        }
        ID3D12Device* const device = graphics_->GetDevice();
        UploadContext* const uploadContext = graphics_->GetUploadContext();
        if (!device || !uploadContext) {
            return false;
        }

        D3D12_RESOURCE_DESC regionDesc = texture_.Get()->GetDesc();
        regionDesc.Width = width;
        regionDesc.Height = height;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT rowCount = 0;
        UINT64 rowBytes = 0;
        UINT64 totalBytes = 0;
        device->GetCopyableFootprints(&regionDesc, 0, 1, 0, &footprint, &rowCount, &rowBytes, &totalBytes);

        Microsoft::WRL::ComPtr<ID3D12Resource> staging =
            ResourceFactory::CreateBufferResource(device, static_cast<size_t>(totalBytes));
        uint8_t* mapped = nullptr;
        if (!staging || FAILED(staging->Map(0, nullptr, reinterpret_cast<void**>(&mapped)))) {
            return false;
        }
        const auto* const bytes = static_cast<const uint8_t*>(source);
        const size_t copyBytes = static_cast<size_t>(width) * bytesPerTexel_;
        for (uint32_t row = 0; row < height; ++row) {
            std::memcpy(mapped + footprint.Offset + static_cast<size_t>(row) * footprint.Footprint.RowPitch,
                bytes + static_cast<size_t>(y + row) * sourceRowBytes + static_cast<size_t>(x) * bytesPerTexel_, copyBytes);
        }
        staging->Unmap(0, nullptr);

        UploadContext::ScopedRecording recording = uploadContext->BeginRecording();
        if (!recording.IsValid()) {
            return false;
        }
        Barrier::Transition(recording.List(), texture_, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = texture_.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        destination.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION copySource{};
        copySource.pResource = staging.Get();
        copySource.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        copySource.PlacedFootprint = footprint;
        recording.List()->CopyTextureRegion(&destination, x, y, 0, &copySource, nullptr);
        Barrier::Transition(recording.List(), texture_,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        recording.KeepAlive(std::move(staging));
        return true;
    }

    bool CpuWritableTexture2D::UploadAll(const void* source)
    {
        return Upload(source, static_cast<size_t>(width_) * bytesPerTexel_, 0, 0, width_, height_);
    }

    void CpuWritableTexture2D::Release()
    {
        srv_.Reset();
        if (texture_.IsValid()) {
            if (graphics_) {
                graphics_->DeferredRelease().PushForCurrentFrame(Microsoft::WRL::ComPtr<ID3D12Resource>(texture_.Get()));
            }
            texture_.Release();
        }
        width_ = 0;
        height_ = 0;
        bytesPerTexel_ = 0;
        format_ = DXGI_FORMAT_UNKNOWN;
        srvFormat_ = DXGI_FORMAT_UNKNOWN;
    }
}
