#pragma once

#include "RenderPass.h"

namespace CoreEngine
{
    /// @brief 点光源・スポット・エリアの値を GPU へ写し、升ごとに届くライトの格子を作るパス（ライトを読むパスより先に置く）
    class LightGridPass final : public RenderPass
    {
    public:
        const char* GetName() const override { return "LightGridPass"; }
        void Execute(const RenderContext& context) override;
    };
}
