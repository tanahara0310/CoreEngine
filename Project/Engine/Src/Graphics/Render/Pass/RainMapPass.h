#pragma once

#include "RenderPass.h"

namespace CoreEngine
{
    /// @brief 雨が当たる所を見分ける地図を、要る区画だけ作り直すパス（加速構造を組んだ後に置く）
    class RainMapPass final : public RenderPass
    {
    public:
        const char* GetName() const override { return "RainMapPass"; }
        void Execute(const RenderContext& context) override;
    };
}
