#pragma once

#include "Graphics/Pipeline/ComputePass.h"
#include "Graphics/RHI/Descriptor/DescriptorHandle.h"
#include "Graphics/RHI/Resource/GpuResource.h"

#include <array>
#include <cstdint>
#include <d3d12.h>

namespace CoreEngine
{
    class GraphicsCore;
    class ShaderProgramCache;
    struct ViewInfo;

    /// @brief ざらついた絵から物の形と模様を見分けるための、手がかりの絵（DLSS Ray Reconstruction へ渡す）
    class RayReconstructionGuides
    {
    public:
        enum Guide : uint32_t {
            DiffuseAlbedo = 0, ///< 面の色（金属の分を引いた値。背景は 0.5）
            SpecularAlbedo,    ///< 映り込みの強さ（背景は 0）
            NormalRoughness,   ///< rgb = ワールド空間の法線・a = 粗さ
            SpecularDistance,  ///< 映り込みのレイが当たった距離 [m]（背景は表せる最大の値）
            GuideCount
        };

        /// @brief 手がかりの元になる絵（どれも SRV）
        struct Input {
            const ViewInfo* view = nullptr;
            D3D12_GPU_DESCRIPTOR_HANDLE depth{};            ///< シーンの深度
            D3D12_GPU_DESCRIPTOR_HANDLE albedo{};           ///< G-Buffer の色
            D3D12_GPU_DESCRIPTOR_HANDLE normalRoughness{};  ///< G-Buffer の法線と粗さ
            D3D12_GPU_DESCRIPTOR_HANDLE emissiveMetallic{}; ///< G-Buffer の発光と金属
            D3D12_GPU_DESCRIPTOR_HANDLE reflectionTrace{};  ///< 映り込みのレイの結果（空 = 撃っていない）
        };

        /// @brief シェーダを作る
        /// @return 使えるなら true
        bool Initialize(GraphicsCore* graphics, ShaderProgramCache& shaderPrograms);

        /// @brief 描く大きさの絵をそろえる
        /// @return そろったら true
        bool EnsureTextures(uint32_t width, uint32_t height);

        /// @brief 手がかりを書き、計算シェーダが読める状態にする
        void Write(ID3D12GraphicsCommandList* cmdList, const Input& input);

        /// @brief 絵を手放す
        void ReleaseTextures();

        ID3D12Resource* GetResource(Guide guide) const { return images_[guide].resource.Get(); }
        D3D12_GPU_DESCRIPTOR_HANDLE GetSrv(Guide guide) const { return images_[guide].srv.gpuHandle; }

    private:
        struct Image {
            GpuResource resource;
            DescriptorHandle srv;
            DescriptorHandle uav;
        };

        GraphicsCore* graphics_ = nullptr;
        ComputePass pass_;
        std::array<Image, GuideCount> images_;
        uint32_t width_ = 0;
        uint32_t height_ = 0;
    };
}
