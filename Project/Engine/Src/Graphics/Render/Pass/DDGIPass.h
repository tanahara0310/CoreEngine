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

    /// @brief 画面の画素ごとに動く光の照り返し（DDGI）を読み、遅延ライティングが読む画像へ書く段
    /// @details ビューごとに書く。点を測っていないフレームは書かない（遅延ライティングは空の光で照らす）。
    class DDGIScreenPass : public RenderPass {
    public:
        const char* GetName() const override { return "DDGIScreen"; }
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;
        void Execute(const RenderContext& context) override;
    };
}
