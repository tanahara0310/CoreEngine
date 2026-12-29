#pragma once

#include "Graphics/Pipeline/ComputePass.h"
#include "Graphics/RHI/Descriptor/DescriptorHandle.h"
#include "Graphics/RHI/Resource/GpuResource.h"

#include <d3d12.h>

namespace CoreEngine
{
    class GraphicsCore;
    class ShaderProgramCache;

    /// @brief 雨粒の輪が広がる水面の傾きの画像（繰り返して水たまりへ敷き詰める）
    class RainRippleMap
    {
    public:
        /// @brief シェーダと画像を作る
        /// @return 使えるなら true
        bool Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms);

        /// @brief 今の時刻の波紋を描く
        /// @param time 時刻 [秒]
        /// @param amount 雨の強さ [0,1]
        void Update(ID3D12GraphicsCommandList* cmdList, float time, float amount);

        /// @brief 傾きの画像
        D3D12_GPU_DESCRIPTOR_HANDLE GetSlopes() const { return srv_.gpuHandle; }

    private:
        GraphicsCore* graphics_ = nullptr;
        ComputePass pass_;
        GpuResource slopes_;
        DescriptorHandle srv_{};
        DescriptorHandle uav_{};
    };
}
