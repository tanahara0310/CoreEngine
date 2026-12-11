#pragma once

#include "Graphics/RootSignature/RootSlot.h"

#include <d3d12.h>
#include <wrl.h>

#include <cstdint>
#include <memory>

namespace CoreEngine
{
    class GraphicsCore;
    class PipelineStateManager;
    class RootSignatureManager;
    class ShaderProgramCache;

    /// @brief 地形を G バッファへ描く PSO と、カメラを囲む入れ子の格子（全部の地形で共用）
    class TerrainRenderPipeline {
    public:
        static constexpr uint32_t kGridCells = 128;   ///< 段の一辺のマスの数
        static constexpr uint32_t kRingCount = 6;     ///< 真ん中の格子を囲む輪の数
        static constexpr uint32_t kLevelCount = kRingCount + 1;
        static constexpr uint32_t kHoleBegin = 34;    ///< 輪で描かないマスの始まり（内側の段が描く）
        static constexpr uint32_t kHoleEnd = 96;      ///< 輪で描かないマスの終わり（含まない）
        static constexpr float kBlendCells = 4.0f;    ///< 段の端から外側の段の形へ寄せる幅（外側の段のマス）

        /// @brief 共用の物を取る（無ければ作る。作れなければ nullptr）
        static std::shared_ptr<TerrainRenderPipeline> Acquire(GraphicsCore& graphics, ShaderProgramCache& shaders);

        ~TerrainRenderPipeline();
        TerrainRenderPipeline(const TerrainRenderPipeline&) = delete;
        TerrainRenderPipeline& operator=(const TerrainRenderPipeline&) = delete;

        /// @brief ルートシグネチャ・PSO・頂点と索引を積む
        void Bind(ID3D12GraphicsCommandList* cmdList) const;

        /// @brief 定数（gTerrain）を差す所
        RootSlot GetConstantsSlot() const { return constantsSlot_; }
        /// @brief 高さの図（gHeightMap）を差す所
        RootSlot GetHeightMapSlot() const { return heightMapSlot_; }
        RootSlot GetSurfaceConstantsSlot() const { return surfaceConstantsSlot_; }
        RootSlot GetControlMapSlot() const { return controlMapSlot_; }
        RootSlot GetColorMapSlot() const { return colorMapSlot_; }
        RootSlot GetMaterialsSlot() const { return materialsSlot_; }
        /// @brief 全部の段を描く索引の数
        uint32_t GetIndexCount() const { return indexCount_; }

    private:
        TerrainRenderPipeline() = default;
        bool Initialize(GraphicsCore& graphics, ShaderProgramCache& shaders);

        GraphicsCore* graphics_ = nullptr;
        std::shared_ptr<RootSignatureManager> rootSignature_;
        std::shared_ptr<PipelineStateManager> pipelineStates_;
        ID3D12PipelineState* pipelineState_ = nullptr;
        Microsoft::WRL::ComPtr<ID3D12Resource> vertexBuffer_;
        Microsoft::WRL::ComPtr<ID3D12Resource> indexBuffer_;
        D3D12_VERTEX_BUFFER_VIEW vertexBufferView_{};
        D3D12_INDEX_BUFFER_VIEW indexBufferView_{};
        uint32_t indexCount_ = 0;
        RootSlot constantsSlot_{};
        RootSlot heightMapSlot_{};
        RootSlot surfaceConstantsSlot_{};
        RootSlot controlMapSlot_{};
        RootSlot colorMapSlot_{};
        RootSlot materialsSlot_{};
    };
}
