#pragma once

#include "GeometryPass.h"

namespace CoreEngine
{
    /// @brief 降っている雨粒と、地面で跳ねる水を描くパス（半透明の後）
    class RainDropPass final : public ForwardQueuePassBase
    {
    public:
        const char* GetName() const override { return "RainDropPass"; }

        /// @brief 雨が降っているフレームだけ、描く先を宣言する
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;
        void Execute(const RenderContext& context) override;

    protected:
        void DrawQueue(const RenderContext& context) override;

    private:
        bool isRaining_ = false;
    };
}
