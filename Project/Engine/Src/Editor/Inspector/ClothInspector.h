#pragma once
#ifdef CORE_EDITOR

namespace CoreEngine
{
    class ClothComponent;
}

namespace CoreEngine::InspectorRenderer
{
    struct DrawContext;
}

/// @brief 布のインスペクタ（欄を見出しで分け、停止中に揺らす「試しに揺らす」と、動ける割合を塗る筆を出す）
namespace CoreEngine::Editor::ClothInspector
{
    /// @return 値を変えたら true
    bool Draw(ClothComponent& cloth, const InspectorRenderer::DrawContext& context);
}

#endif
