#pragma once

#include "RenderPass.h"
#include "Graphics/Cloth/ClothSimulation.h"

#include <vector>

namespace CoreEngine
{
    /// @brief シーンの布を GPU で 1 フレーム分進め、描く頂点を書くパス（加速構造と描画より前）
    class ClothPass final : public RenderPass
    {
    public:
        const char* GetName() const override { return "ClothPass"; }
        void Execute(const RenderContext& context) override;

    private:
        std::vector<ClothFrameInput> inputs_;
        std::vector<ClothBodyInput> bodies_;
        uint64_t lastFrameNumber_ = UINT64_MAX;
    };
}
