#pragma once

#include "Graphics/RHI/Descriptor/UniqueDescriptor.h"
#include "Graphics/RHI/Resource/GpuResource.h"

#include <d3d12.h>

#include <cstddef>
#include <cstdint>

namespace CoreEngine
{
    class GraphicsCore;

    /// @brief CPU の値の並びから矩形ごとに書き直せる 2D テクスチャ（ミップ無し・シェーダーで読む）
    class CpuWritableTexture2D {
    public:
        CpuWritableTexture2D() = default;
        ~CpuWritableTexture2D();
        CpuWritableTexture2D(const CpuWritableTexture2D&) = delete;
        CpuWritableTexture2D& operator=(const CpuWritableTexture2D&) = delete;

        /// @brief 大きさと形式を揃える（違えば作り直す）
        /// @param srvFormat シェーダーで読む形式（format と同じなら DXGI_FORMAT_UNKNOWN）
        /// @param bytesPerTexel 1 テクセルのバイト数
        /// @return 作り直したら true（中身は決まっていないので全部を写す）
        bool Ensure(GraphicsCore& graphics, uint32_t width, uint32_t height, DXGI_FORMAT format, DXGI_FORMAT srvFormat,
                    uint32_t bytesPerTexel, const char* debugName);

        /// @brief 矩形 [x, x + width) × [y, y + height) を写す
        /// @param source テクスチャ全体の左上に当たる値を指す（行の間隔は sourceRowBytes）
        bool Upload(const void* source, size_t sourceRowBytes, uint32_t x, uint32_t y, uint32_t width, uint32_t height);

        /// @brief 全部を写す（source の行の間隔は 幅 × bytesPerTexel）
        bool UploadAll(const void* source);

        /// @brief テクスチャと SRV を放す（GPU が使い終えてから消える）
        void Release();

        bool IsValid() const { return texture_.IsValid() && srv_.IsValid(); }
        uint32_t GetWidth() const { return width_; }
        uint32_t GetHeight() const { return height_; }
        D3D12_GPU_DESCRIPTOR_HANDLE GetSrvGpu() const { return srv_.Gpu(); }

        /// @brief SRV のシェーダー可視ヒープの中の番号（ResourceDescriptorHeap で引く）
        uint32_t GetSrvHeapIndex() const { return srv_.Get().index; }

    private:
        GraphicsCore* graphics_ = nullptr;
        GpuResource texture_;
        UniqueDescriptor srv_;
        uint32_t width_ = 0;
        uint32_t height_ = 0;
        uint32_t bytesPerTexel_ = 0;
        DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
        DXGI_FORMAT srvFormat_ = DXGI_FORMAT_UNKNOWN;
    };
}
