#pragma once

#include "Graphics/Pipeline/ComputePass.h"

#include <cstdint>
#include <d3d12.h>

namespace CoreEngine
{
    class GraphicsCore;
    class ShaderProgramCache;

    /// @brief 小さく描いた絵を、画面の大きさへ直す計算
    class Upscaler
    {
    public:
        /// @brief 1 回の計算に渡す絵
        struct Input {
            D3D12_GPU_DESCRIPTOR_HANDLE color{};  ///< 小さく描いたシーンの絵（SRV）
            D3D12_GPU_DESCRIPTOR_HANDLE output{}; ///< 画面の大きさの絵（UAV）
            uint32_t outputWidth = 0;
            uint32_t outputHeight = 0;
        };

        /// @brief シェーダを作る
        /// @return 使えるなら true
        bool Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms);
        bool IsInitialized() const { return isInitialized_; }

        /// @brief 絵を画面の大きさへ直す
        void Execute(ID3D12GraphicsCommandList* cmdList, const Input& input);

    private:
        ComputePass stretchPass_; ///< 重ねずに引き伸ばすだけの計算
        bool isInitialized_ = false;
    };
}
