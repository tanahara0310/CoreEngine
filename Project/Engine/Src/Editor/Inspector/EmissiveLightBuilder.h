#pragma once

#ifdef CORE_EDITOR

namespace CoreEngine
{
    class MaterialComponent;
}

/// @brief 光る材質の面から、同じ形・同じ明るさのライトを作る
namespace CoreEngine::Editor::EmissiveLightBuilder
{
    /// @brief 材質の欄の後に、ライトを作るボタンを描く（光らない材質なら何も描かない）
    void DrawSection(MaterialComponent& material);
}

#endif // CORE_EDITOR
