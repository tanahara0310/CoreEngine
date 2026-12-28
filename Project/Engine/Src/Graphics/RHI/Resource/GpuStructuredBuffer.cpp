#include "pch.h"
#include "GpuStructuredBuffer.h"

#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Graphics/RHI/Resource/ResourceProfileZone.h"
#include "Utility/Logger/Logger.h"

#include <string>

namespace CoreEngine
{
    bool GpuStructuredBuffer::Create(
        GraphicsCore& graphics, uint32_t stride, uint32_t elementCount, const char* debugName)
    {
        ID3D12Device* const device = graphics.GetDevice();
        D3D12_HEAP_PROPERTIES heapProperties{};
        heapProperties.Type = D3D12_HEAP_TYPE_DEFAULT;
        const D3D12_RESOURCE_DESC resourceDesc = ResourceFactory::MakeBufferDesc(
            static_cast<UINT64>(elementCount) * stride, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
        CORE_PROFILE_CREATE_RESOURCE("CreateBuffer", device, resourceDesc);
        if (FAILED(device->CreateCommittedResource(&heapProperties, D3D12_HEAP_FLAG_NONE, &resourceDesc,
                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&buffer)))) {
            Logger::GetInstance().Errorf(LogCategory::Graphics, LogSubCategory::RenderTarget,
                "GpuStructuredBuffer: {} を作れませんでした", debugName);
            return false;
        }

        D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
        uavDesc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        uavDesc.Buffer.NumElements = elementCount;
        uavDesc.Buffer.StructureByteStride = stride;
        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srvDesc.Buffer.NumElements = elementCount;
        srvDesc.Buffer.StructureByteStride = stride;

        DescriptorAllocator& descriptors = *graphics.GetDescriptorAllocator();
        uav = UniqueDescriptor(descriptors,
            descriptors.CreateUAV(buffer.Get(), uavDesc, std::string(debugName) + "_UAV"));
        srv = UniqueDescriptor(descriptors,
            descriptors.CreateSRV(buffer.Get(), srvDesc, std::string(debugName) + "_SRV"));
        resource.Reset(std::move(buffer), D3D12_RESOURCE_STATE_COMMON);
        return true;
    }

    void GpuStructuredBuffer::Release(GraphicsCore& graphics)
    {
        if (resource) {
            graphics.DeferRelease(resource.Get());
            resource.Release();
        }
        uav.Reset();
        srv.Reset();
    }
}
