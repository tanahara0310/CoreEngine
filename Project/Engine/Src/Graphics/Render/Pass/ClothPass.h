#pragma once

#include "RenderPass.h"
#include "Graphics/Cloth/ClothSimulation.h"

#include <vector>

namespace CoreEngine
{
    class ClothComponent;

    /// @brief シーンの布を GPU で 1 フレーム分進め、描く頂点を書くパス（加速構造と描画より前）
    class ClothPass final : public RenderPass
    {
    public:
        const char* GetName() const override { return "ClothPass"; }
        void Execute(const RenderContext& context) override;

    private:
        /// @brief 布ごとに計算の細かさを選び、骨で動くモデルの頂点を用意する
        /// @param isAdvancing 時間が進むフレームか
        void ChooseRates(const RenderContext& context, bool isAdvancing);

        std::vector<ClothFrameInput> inputs_;
        std::vector<ClothComponent*> cloths_; ///< inputs_ と同じ並び
        std::vector<ClothBodyInput> bodies_;
        uint64_t lastFrameNumber_ = UINT64_MAX;
    };
}
