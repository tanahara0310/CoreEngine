#pragma once

#include "RenderPass.h"

namespace CoreEngine
{
    /// @brief 水面の前に、画面の深度を写しへ写すパス
    /// @details 水面（水の厚みを測る）と、シェーダーグラフの Scene Depth を読む半透明が写しを読む。
    ///          水面を描くフレームと、前のフレームで半透明が深度を読んだフレームだけ Graph に入る。
    class SceneDepthCopyPass : public RenderPass {
    public:
        SceneDepthCopyPass() = default;
        ~SceneDepthCopyPass() override = default;

        const char* GetName() const override { return "SceneDepthCopy"; }

        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;

        /// @brief このフレームで写すかを深度から受け取る
        void ConfigureForView(const RenderContext& context) override;

        /// @brief 写すフレームだけ有効
        bool IsEnabledForView(const RenderViewSettings& view) const override;

        void Execute(const RenderContext& context) override;

    private:
        bool copyWanted_ = false;
    };
}
