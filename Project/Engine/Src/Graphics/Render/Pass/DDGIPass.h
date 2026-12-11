#pragma once

#include "RenderPass.h"

namespace CoreEngine
{
    /// @brief 動く光の照り返し（DDGI）の点を測って混ぜる段
    /// @details ビューが複数あっても、フレームに 1 回だけ撃つ。
    class DDGIUpdatePass : public RenderPass {
    public:
        const char* GetName() const override { return "DDGIUpdate"; }
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;
        void Execute(const RenderContext& context) override;
    };
}
