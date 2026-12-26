#pragma once

#ifdef CORE_EDITOR

namespace CoreEngine
{
class ClothBodyComponent;

/// @brief Inspector の「布に当たる体」のカプセルの編集セクション
namespace ClothBodyInspector
{
    /// @brief カプセルの一覧と編集 UI を描画し、今のカプセルを線で見せる
    /// @return 値が変更されたら true
    bool Draw(ClothBodyComponent& body);
}
}

#endif // CORE_EDITOR
