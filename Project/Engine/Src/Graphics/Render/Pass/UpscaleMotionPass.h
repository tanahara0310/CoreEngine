#pragma once
#include "RenderPass.h"

namespace CoreEngine
{
    /// @brief 超解像に渡す、画素ごとの動きを書くパス
    /// @details 前の絵を重ねる方式を使うフレームだけ動く。
    class UpscaleMotionPass final : public RenderPass {
    public:
        const char* GetName() const override { return "UpscaleMotionPass"; }
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;

        /// @brief GameView のみ実行する
        bool IsEnabledForView(const RenderViewSettings& view) const override {
            return view.viewType == RenderViewType::GameView;
        }

        void Execute(const RenderContext& context) override;

        /// @brief このフレームで動きを書くか
        static bool IsActive(const RenderContext& context);
    };
}
