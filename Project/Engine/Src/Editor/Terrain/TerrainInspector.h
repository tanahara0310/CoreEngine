#pragma once
#ifdef CORE_EDITOR

namespace CoreEngine
{
    class TerrainComponent;
}

namespace CoreEngine::InspectorRenderer
{
    struct DrawContext;
}

/// @brief 地形のインスペクタ（欄を見出しで分け、資産を作る・作り直すボタンと区画の数を出す）
namespace CoreEngine::Editor::TerrainInspector
{
    /// @return 値を変えたら true
    bool Draw(TerrainComponent& terrain, const InspectorRenderer::DrawContext& context);
}

#endif
