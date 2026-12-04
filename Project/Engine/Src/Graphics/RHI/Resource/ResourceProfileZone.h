#pragma once

/// @file ResourceProfileZone.h
/// @brief GPU の資源を作る区間（大きさと形を区間の文に添える）

#include "Utility/Profiler/ProfileZone.h"

#if CORE_TRACY_ENABLED

#include <d3d12.h>

#include <format>
#include <string>
#include <type_traits>

namespace CoreEngine::ResourceProfile
{
    /// @brief よく使う形式の短い名前（無ければ番号）
    inline std::string FormatName(DXGI_FORMAT format)
    {
        switch (format) {
        case DXGI_FORMAT_R32G32B32A32_FLOAT: return "RGBA32F";
        case DXGI_FORMAT_R16G16B16A16_FLOAT: return "RGBA16F";
        case DXGI_FORMAT_R16G16B16A16_UNORM: return "RGBA16";
        case DXGI_FORMAT_R32G32_FLOAT: return "RG32F";
        case DXGI_FORMAT_R16G16_FLOAT: return "RG16F";
        case DXGI_FORMAT_R32_FLOAT: return "R32F";
        case DXGI_FORMAT_R16_FLOAT: return "R16F";
        case DXGI_FORMAT_R32_UINT: return "R32U";
        case DXGI_FORMAT_R32_TYPELESS: return "R32";
        case DXGI_FORMAT_R8_UNORM: return "R8";
        case DXGI_FORMAT_R8G8_UNORM: return "RG8";
        case DXGI_FORMAT_R8G8B8A8_UNORM: return "RGBA8";
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return "RGBA8 sRGB";
        case DXGI_FORMAT_B8G8R8A8_UNORM: return "BGRA8";
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return "BGRA8 sRGB";
        case DXGI_FORMAT_R10G10B10A2_UNORM: return "RGB10A2";
        case DXGI_FORMAT_R11G11B10_FLOAT: return "R11G11B10F";
        case DXGI_FORMAT_D32_FLOAT: return "D32";
        case DXGI_FORMAT_D24_UNORM_S8_UINT: return "D24S8";
        case DXGI_FORMAT_BC1_UNORM: return "BC1";
        case DXGI_FORMAT_BC1_UNORM_SRGB: return "BC1 sRGB";
        case DXGI_FORMAT_BC3_UNORM: return "BC3";
        case DXGI_FORMAT_BC3_UNORM_SRGB: return "BC3 sRGB";
        case DXGI_FORMAT_BC4_UNORM: return "BC4";
        case DXGI_FORMAT_BC5_UNORM: return "BC5";
        case DXGI_FORMAT_BC6H_UF16: return "BC6H";
        case DXGI_FORMAT_BC7_UNORM: return "BC7";
        case DXGI_FORMAT_BC7_UNORM_SRGB: return "BC7 sRGB";
        default: return std::format("形式 {}", static_cast<int>(format));
        }
    }

    /// @brief 区間の文へ資源の大きさ（バイト）と、画像なら形（幅×高さ×奥行きか枚数・ミップの数・形式）を足す
    template <class DeviceT>
    void Describe(tracy::ScopedZone& zone, const DeviceT& device, const D3D12_RESOURCE_DESC& desc)
    {
        if (!zone.IsActive()) {
            return;
        }
        if (desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) {
            ProfileDetail::AddZoneCount(zone, "大きさ", desc.Width);
            return;
        }
        ID3D12Device* raw = nullptr;
        if constexpr (std::is_pointer_v<DeviceT>) {
            raw = device;
        } else {
            raw = device.Get();
        }
        if (raw) {
            ProfileDetail::AddZoneCount(zone, "大きさ", raw->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes);
        }
        ProfileDetail::AddZoneLine(zone, "形", std::format("{}×{}×{}・ミップ {}・{}",
            desc.Width, desc.Height, desc.DepthOrArraySize, desc.MipLevels, FormatName(desc.Format)));
    }
}

/// @brief この行からスコープの終わりまでを資源を作る区間 name（文字列リテラル）にし、desc の大きさと形を添える
#define CORE_PROFILE_CREATE_RESOURCE(name, device, desc)                         \
    CORE_PROFILE_ZONE_NAMED(coreCreateResourceZone_, name);                      \
    ::CoreEngine::ResourceProfile::Describe(coreCreateResourceZone_, (device), (desc))

#else

#define CORE_PROFILE_CREATE_RESOURCE(name, device, desc) ((void)0)

#endif
