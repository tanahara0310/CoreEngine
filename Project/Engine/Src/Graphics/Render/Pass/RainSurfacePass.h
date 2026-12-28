#pragma once

#include "Graphics/Rain/RainGpuTypes.h"
#include "RenderPass.h"

#include <vector>

namespace CoreEngine
{
    /// @brief 雨が当たる面の材質（G バッファ）を書き換えるパス
    class RainSurfacePass final : public RenderPass
    {
    public:
        const char* GetName() const override { return "RainSurfacePass"; }

        /// @brief 濡れた面があるフレームだけ、読み書きを宣言する
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;
        void Execute(const RenderContext& context) override;

    private:
        std::vector<RainGpu::PuddleVolume> puddleVolumes_; ///< 使い回しの入れ物
        bool hasWetSurface_ = false;
    };
}
