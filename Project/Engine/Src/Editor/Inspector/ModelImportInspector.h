#pragma once

#ifdef CORE_EDITOR

#include <filesystem>

/// @brief モデルの取り込み設定（.meta の import）のインスペクタ
/// @details LOD を作るかを選ぶと .meta へ書く。読み込み済みのモデルは作り直さない。
namespace CoreEngine::Editor::ModelImportInspector
{
    /// @brief Project で選んだモデルの取り込み設定を描く
    /// @return モデルとして描いたら true（登録されたモデルでなければ何も描かずに false）
    bool DrawFile(const std::filesystem::path& file);
}

#endif // CORE_EDITOR
