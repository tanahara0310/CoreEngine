#pragma once
#ifdef CORE_EDITOR

namespace CoreEngine
{
    class ScatterComponent;
}

namespace CoreEngine::InspectorRenderer
{
    struct DrawContext;
}

/// @brief 大量配置のインスペクタ（種類の一覧と置いた数）
namespace CoreEngine::Editor::ScatterInspector
{
    /// @return 値を変えたら true
    bool Draw(ScatterComponent& scatter, const InspectorRenderer::DrawContext& context);
}

#endif
