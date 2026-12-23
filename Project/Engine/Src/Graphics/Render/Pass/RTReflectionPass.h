#pragma once

#include "RenderPass.h"

namespace CoreEngine
{
    /// @brief 物の映り込みのレイを撃つ段
    class RTReflectionTracePass : public RenderPass {
    public:
        const char* GetName() const override { return "RTReflectionTrace"; }
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;
        void Execute(const RenderContext& context) override;
    };

    /// @brief 物の映り込み：まわりの画素のレイを借りて混ぜる段
    class RTReflectionResolvePass : public RenderPass {
    public:
        const char* GetName() const override { return "RTReflectionResolve"; }
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;
        void Execute(const RenderContext& context) override;
    };

    /// @brief 物の映り込み：前のフレームの結果と重ねる段
    class RTReflectionTemporalPass : public RenderPass {
    public:
        const char* GetName() const override { return "RTReflectionTemporal"; }
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;
        void Execute(const RenderContext& context) override;
    };

    /// @brief 物の映り込み：残ったざらざらをならす段（出力を FrameBlackboard::RTReflection へ載せる）
    /// @details 撃たないフレームは載せない（遅延ライティングは空の映り込みだけで照らす）。
    class RTReflectionBlurPass : public RenderPass {
    public:
        const char* GetName() const override { return "RTReflectionBlur"; }
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;
        void Execute(const RenderContext& context) override;
    };
}
