#pragma once

#include "Graphics/RHI/Descriptor/UniqueDescriptor.h"
#include "Graphics/RHI/Resource/GpuResource.h"

#include <d3d12.h>
#include <cstdint>
#include <string>

namespace CoreEngine
{
    class BarrierBatch;
    class GraphicsCore;

    /// @brief 変形した後の頂点と、1 フレーム前の位置を持つ GPU のバッファ
    /// @details 骨の変形（SkinningComputeDispatcher）と布の計算（ClothSimulation）がコンピュートシェーダで書き、
    ///          描画・レイトレーシング・縁取りが読む。頂点の並びは VertexData と同じ。
    class DeformedVertexBuffers
    {
    public:
        /// @brief 変形した後の頂点を読むときの状態（頂点バッファ・BLAS の入力・レイが当たった面の取り出し）
        static constexpr D3D12_RESOURCE_STATES kVertexReadState =
            D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER
            | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

        /// @brief バッファとビューを作る
        /// @param name デバッグ名の頭
        void Create(GraphicsCore& graphics, UINT vertexCount, const std::string& name);

        /// @brief 描画中のフレームが終わってから返すよう、バッファを預ける
        void DeferRelease(GraphicsCore& graphics);

        /// @brief 両方のバッファを UAV として書ける状態にする
        void BeginWrite(BarrierBatch& barriers);

        /// @brief 書き込みを待ち、両方のバッファを読める状態にする
        /// @param moved 頂点の位置が前に書いたときから変わったか
        void EndWrite(BarrierBatch& barriers, bool moved);

        /// @brief 変形した後の頂点を、頂点バッファと SRV として読める状態にする
        void PrepareRead(ID3D12GraphicsCommandList* cmdList);

        /// @brief 頂点の位置が変わるたびに進む番号
        uint64_t GetVersion() const { return version_; }

        ID3D12Resource* GetVertexResource() const { return vertices_.Get(); }
        const D3D12_VERTEX_BUFFER_VIEW& GetVertexBufferView() const { return vertexBufferView_; }

        /// @brief 変形した後の頂点の UAV（RWStructuredBuffer）
        D3D12_GPU_DESCRIPTOR_HANDLE GetVertexUav() const { return vertexUav_.Gpu(); }
        /// @brief 1 フレーム前の位置の UAV（RWStructuredBuffer<float4>・頂点の番号で引く）
        D3D12_GPU_DESCRIPTOR_HANDLE GetPrevPositionUav() const { return prevPositionUav_.Gpu(); }
        /// @brief 1 フレーム前の位置の SRV（StructuredBuffer<float4>・頂点シェーダが動きベクトルに使う）
        D3D12_GPU_DESCRIPTOR_HANDLE GetPrevPositionSrv() const { return prevPositionSrv_.Gpu(); }
        /// @brief 変形した後の頂点の ByteAddressBuffer SRV のヒープ内インデックス（レイが当たった面の取り出し用）
        uint32_t GetVertexHeapIndex() const { return vertexRawSrv_.IsValid() ? vertexRawSrv_.Index() : UINT32_MAX; }

    private:
        GpuResource vertices_;
        D3D12_VERTEX_BUFFER_VIEW vertexBufferView_{};
        UniqueDescriptor vertexUav_;
        UniqueDescriptor vertexRawSrv_;

        GpuResource prevPositions_;
        UniqueDescriptor prevPositionUav_;
        UniqueDescriptor prevPositionSrv_;

        uint64_t version_ = 0;
    };
}
