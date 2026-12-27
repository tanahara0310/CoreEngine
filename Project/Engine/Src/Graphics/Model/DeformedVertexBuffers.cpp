#include "pch.h"
#include "DeformedVertexBuffers.h"

#include "Graphics/Model/ModelData.h"
#include "Graphics/RHI/Barrier/BarrierBatch.h"
#include "Graphics/RHI/Descriptor/DescriptorAllocator.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"

namespace CoreEngine
{
    namespace
    {
        /// 頂点 1 つ分のバイト数
        constexpr UINT kVertexStride = UINT(sizeof(VertexData));
        /// 1 フレーム前の位置 1 つ分のバイト数（float4）
        constexpr UINT kPrevPositionStride = UINT(sizeof(float) * 4);

        /// @brief UAV として書けるバッファを作る
        void CreateWritableBuffer(GraphicsCore& graphics, UINT64 bytes, GpuResource& out)
        {
            const D3D12_RESOURCE_DESC desc =
                ResourceFactory::MakeBufferDesc(bytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            out.Reset(
                ResourceFactory::CreateTextureResource(graphics.GetDevice(), desc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }

        D3D12_UNORDERED_ACCESS_VIEW_DESC StructuredUavDesc(UINT count, UINT stride)
        {
            D3D12_UNORDERED_ACCESS_VIEW_DESC desc{};
            desc.Format = DXGI_FORMAT_UNKNOWN;
            desc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            desc.Buffer.NumElements = count;
            desc.Buffer.StructureByteStride = stride;
            return desc;
        }
    }

    void DeformedVertexBuffers::Create(GraphicsCore& graphics, UINT vertexCount, const std::string& name)
    {
        DescriptorAllocator& descriptors = *graphics.GetDescriptorAllocator();

        const UINT64 vertexBytes = static_cast<UINT64>(kVertexStride) * vertexCount;
        CreateWritableBuffer(graphics, vertexBytes, vertices_);
        vertexUav_ = UniqueDescriptor(descriptors, descriptors.CreateUAV(
            vertices_.Get(), StructuredUavDesc(vertexCount, kVertexStride), name + " OutputVertexUAV"));

        D3D12_SHADER_RESOURCE_VIEW_DESC rawDesc{};
        rawDesc.Format = DXGI_FORMAT_R32_TYPELESS;
        rawDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        rawDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        rawDesc.Buffer.NumElements = static_cast<UINT>(vertexBytes / sizeof(uint32_t));
        rawDesc.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
        vertexRawSrv_ = UniqueDescriptor(descriptors, descriptors.CreateSRV(
            vertices_.Get(), rawDesc, name + " OutputVertexRawSRV"));

        vertexBufferView_.BufferLocation = vertices_.GpuAddress();
        vertexBufferView_.SizeInBytes = static_cast<UINT>(vertexBytes);
        vertexBufferView_.StrideInBytes = kVertexStride;

        CreateWritableBuffer(graphics, static_cast<UINT64>(kPrevPositionStride) * vertexCount, prevPositions_);
        prevPositionUav_ = UniqueDescriptor(descriptors, descriptors.CreateUAV(
            prevPositions_.Get(), StructuredUavDesc(vertexCount, kPrevPositionStride), name + " PrevPositionUAV"));

        D3D12_SHADER_RESOURCE_VIEW_DESC prevDesc{};
        prevDesc.Format = DXGI_FORMAT_UNKNOWN;
        prevDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        prevDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        prevDesc.Buffer.NumElements = vertexCount;
        prevDesc.Buffer.StructureByteStride = kPrevPositionStride;
        prevPositionSrv_ = UniqueDescriptor(descriptors, descriptors.CreateSRV(
            prevPositions_.Get(), prevDesc, name + " PrevPositionSRV"));
    }

    void DeformedVertexBuffers::DeferRelease(GraphicsCore& graphics)
    {
        graphics.DeferRelease(vertices_.Get());
        vertices_.Release();
        graphics.DeferRelease(prevPositions_.Get());
        prevPositions_.Release();
    }

    void DeformedVertexBuffers::BeginWrite(BarrierBatch& barriers)
    {
        barriers.Transition(vertices_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        barriers.Transition(prevPositions_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }

    void DeformedVertexBuffers::EndWrite(BarrierBatch& barriers, bool moved)
    {
        barriers.UAV(vertices_);
        barriers.UAV(prevPositions_);
        barriers.Transition(vertices_, kVertexReadState);
        barriers.Transition(prevPositions_, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        if (moved) {
            ++version_;
        }
    }

    void DeformedVertexBuffers::PrepareRead(ID3D12GraphicsCommandList* cmdList)
    {
        Barrier::Transition(cmdList, vertices_, kVertexReadState);
    }
}
