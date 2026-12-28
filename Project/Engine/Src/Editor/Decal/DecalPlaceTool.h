#pragma once

#ifdef CORE_EDITOR

#include "Math/Vector/Vector2.h"
#include "Math/Vector/Vector3.h"

#include <string>

namespace CoreEngine
{
    class Camera;
    class GameObject;
    class GameObjectManager;
}

/// @brief シーンの面をクリックして、デカールを貼る道具
/// @details カーソルの下の面に半分の濃さの見本を映し、左クリックした所にオブジェクトを 1 つ作る。
namespace CoreEngine::Editor::DecalPlaceTool
{
    /// @brief .decal のインスペクタに「シーンに貼る」の欄を描く
    /// @param decalPath 選んでいる .decal のアセットのパス。道具を使っている間に変わったら、その見た目で貼り続ける
    void DrawSettings(const std::string& decalPath);

    /// @brief シーンビューの 1 点の下にある面へ、1 枚貼る
    /// @param screen シーンビューの中の位置（左上 0・右下 1）
    /// @param decalPath 貼る .decal のアセットのパス（空なら、見た目を指さないデカールを作る）
    /// @param fallback 面が無いときに置く所（上を向いた面とみなす）
    /// @return 作ったオブジェクト（作れなければ nullptr）
    GameObject* PlaceAt(GameObjectManager& objects, const Camera& camera, const Vector2& screen,
        const std::string& decalPath, const Vector3& fallback);
}

#endif // CORE_EDITOR
