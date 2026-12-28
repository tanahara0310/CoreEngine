#pragma once

#include "RenderPass.h"
#include "Graphics/Decal/DecalRenderer.h"

#include <vector>

namespace CoreEngine
{
    /// @brief 不透明の物の材質（G バッファ）へデカールを貼るパス
    class DecalPass final : public RenderPass
    {
    public:
        const char* GetName() const override { return "DecalPass"; }

        /// @brief 貼る物を集めて選び、1 枚でもあれば読み書きを宣言する
        void DeclareResources(RenderGraphBuilder& builder, const RenderContext& context) override;
        void Execute(const RenderContext& context) override;

    private:
        std::vector<DecalDraw> draws_;
        bool hasVisible_ = false;
    };
}
