#pragma once

#include "Graphics/Pipeline/ComputePass.h"
#include "Graphics/RHI/Resource/PerFrameStructuredBuffer.h"
#include "Graphics/Rain/RainGpuTypes.h"
#include "Graphics/Render/GBuffer/GBufferMaterialTargets.h"

#include <d3d12.h>
#include <span>

namespace CoreEngine
{
    class GraphicsCore;
    class RainMap;
    class ShaderProgramCache;
    struct RainState;
    struct ViewInfo;
    struct WaterSurfaceData;

    /// @brief 濡れの工程が読み書きする物
    struct RainSurfaceInput {
        GBufferMaterialTargets targets;                 ///< 書き換える G バッファ
        const WaterSurfaceData* water = nullptr;        ///< 主の水の状態（水面が無ければ nullptr）
        D3D12_GPU_VIRTUAL_ADDRESS shoreWetness = 0;     ///< 水辺の濡れ跡の定数（DeferredLightingTechnique::WetSurfaceConstants）
        D3D12_GPU_DESCRIPTOR_HANDLE swashWetness{};     ///< 浜を上がった膜の濡れ跡（0 = 読まない）
        const RainMap* map = nullptr;                   ///< 雨が当たる所と、地面の形の地図
        D3D12_GPU_DESCRIPTOR_HANDLE ripples{};          ///< 波紋の傾きの画像
        std::span<const RainGpu::PuddleVolume> puddleVolumes; ///< 水たまりの範囲（kMaxPuddleVolumes 個まで）
    };

    /// @brief 雨が当たる面の材質（G バッファ）を書き換える計算
    class RainSurfaceRenderer
    {
    public:
        /// @brief シェーダを作る
        /// @return 使えるなら true
        bool Initialize(GraphicsCore* graphics, ShaderProgramCache* shaderPrograms);

        /// @brief 面を濡らす
        void Render(ID3D12GraphicsCommandList* cmdList, const ViewInfo& view, const RainState& state,
            const RainSurfaceInput& input);

    private:
        GraphicsCore* graphics_ = nullptr;
        ComputePass pass_;
        PerFrameStructuredBuffer<RainGpu::PuddleVolume> puddleVolumes_;
    };
}
