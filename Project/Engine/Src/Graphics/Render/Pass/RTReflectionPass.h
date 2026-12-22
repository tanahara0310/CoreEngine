#pragma once

#include "RenderPass.h"

namespace CoreEngine
{
    /// @brief 物の映り込みのレイを撃つ段（出力を FrameBlackboard::RTReflection へ載せる）
    /// @details 撃たないフレームは載せない（遅延ライティングは空の映り込みだけで照らす）。
    class RTReflectionTracePass : public RenderPass {
    public:
        const char* GetName() const override { return "RTReflectionTrace"; }
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;
        void Execute(const RenderContext& context) override;
    };
}
