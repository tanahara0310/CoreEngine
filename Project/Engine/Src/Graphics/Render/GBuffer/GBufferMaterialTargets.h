#pragma once

#include <cstdint>
#include <d3d12.h>

namespace CoreEngine
{
    class GBufferManager;
    class RenderGraphBuilder;
    class SceneDepth;

    /// @brief G バッファの材質を書き換える計算が読み書きする画像
    struct GBufferMaterialTargets {
        D3D12_GPU_DESCRIPTOR_HANDLE sceneDepth{};       ///< 深度（SRV）
        D3D12_GPU_DESCRIPTOR_HANDLE motionVector{};     ///< 動きと印（SRV）
        D3D12_GPU_DESCRIPTOR_HANDLE albedoAO{};         ///< 色と AO（UAV）
        D3D12_GPU_DESCRIPTOR_HANDLE normalRoughness{};  ///< 法線と粗さ（UAV）
        D3D12_GPU_DESCRIPTOR_HANDLE emissiveMetallic{}; ///< 発光と金属度（UAV）
        uint32_t width = 0;
        uint32_t height = 0;

        /// @brief 今の G バッファと深度から集める
        static GBufferMaterialTargets Build(const GBufferManager& gBuffer, const SceneDepth& sceneDepth);

        /// @brief 読み書きを宣言する
        static void Declare(RenderGraphBuilder& builder);
    };
}
