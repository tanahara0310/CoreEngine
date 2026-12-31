#pragma once

#include "RenderPass.h"

namespace CoreEngine
{
    /// @brief 大量のライトの照明：霧・半透明の物・水面・粒が読む、影の格子を作るパス
    /// @details 読む物があるフレームだけ作り、LightManager へ渡す。作らないフレームは、どれも影なしで照らす。
    class ManyLightsVolumePass : public RenderPass {
    public:
        const char* GetName() const override { return "ManyLightsVolume"; }
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;
        void Execute(const RenderContext& context) override;
    };
}
