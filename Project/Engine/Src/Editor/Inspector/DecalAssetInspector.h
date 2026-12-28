#pragma once

#ifdef CORE_EDITOR

#include <filesystem>
#include <string>

/// @brief デカールの見た目（.decal）の中身のインスペクタ
/// @details 変えた値は、使っている部品の全部へすぐ効く。編集を終えたら（ドラッグを離したら）ファイルへ書く。
namespace CoreEngine::Editor::DecalAssetInspector
{
    /// @brief Project からドラッグするときのペイロード名（中身はファイル名）
    inline constexpr const char* kPayload = "DECAL_FILE";

    /// @brief Project で選んだ .decal を描く
    /// @return デカールとして描いたら true（.decal でなければ何も描かずに false）
    bool DrawFile(const std::filesystem::path& file);

    /// @brief 新しい .decal を作る
    /// @param folder 置き先のフォルダ
    /// @param name ファイル名（拡張子なし）
    /// @param created 作ったファイルの場所
    /// @param error 作れなかった訳
    /// @return 作れたら true
    bool Create(const std::filesystem::path& folder, const std::string& name,
        std::filesystem::path* created, std::string* error);
}

#endif // CORE_EDITOR
