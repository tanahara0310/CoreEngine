#pragma once

#include "RenderPass.h"

namespace CoreEngine
{
    /// @brief 点光源・スポット・エリアを、大量のライトの照明（ManyLights）で照らすフレームか
    bool IsManyLightsActive(const RenderContext& context);

    /// @brief 大量のライトの照明：ライトの届く升を仕分けて、画素ごとに照らすライトを選ぶ段
    class ManyLightsSelectPass : public RenderPass {
    public:
        const char* GetName() const override { return "ManyLightsSelect"; }
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;
        void Execute(const RenderContext& context) override;
    };

    /// @brief 大量のライトの照明：選んだライトへ影のレイを撃つ段
    class ManyLightsTracePass : public RenderPass {
    public:
        const char* GetName() const override { return "ManyLightsTrace"; }
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;
        void Execute(const RenderContext& context) override;
    };

    /// @brief 大量のライトの照明：光が届いたライトで照らす段
    class ManyLightsShadePass : public RenderPass {
    public:
        const char* GetName() const override { return "ManyLightsShade"; }
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;
        void Execute(const RenderContext& context) override;
    };

    /// @brief 大量のライトの照明：ざらつきを消す段（FrameBlackboard の ManyLightsDiffuse と ManyLightsSpecular へ載せる）
    /// @details 照らさないフレームは載せない（遅延ライティングが、格子のライトを影なしで照らす）
    class ManyLightsDenoisePass : public RenderPass {
    public:
        const char* GetName() const override { return "ManyLightsDenoise"; }
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;
        void Execute(const RenderContext& context) override;
    };
}
