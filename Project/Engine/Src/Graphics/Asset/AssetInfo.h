#pragma once
#include "AssetType.h"
#include <string>
#include <filesystem>
#include <array>
#include <cstdint>

namespace CoreEngine
{
    // アセット情報
    struct AssetInfo
    {
        std::string guid;                    // 一意なID（変更されない）
        std::string name;                    // ファイル名（拡張子なし）
        std::string fileName;                // ファイル名（拡張子あり）
        std::filesystem::path fullPath;      // 完全なパス
        std::filesystem::path relativePath;  // プロジェクトルートからの相対パス
        AssetType type;                      // アセットの種類
        std::string category;                // カテゴリ（Engine/Application など）
        uint64_t lastModified;               // 最終更新時刻（Unix time）
        std::string colorSpace;              // 画像の取り込み設定（.meta の import.colorSpace。"srgb" / "linear" / "normal"、書いていなければ空）
        std::string format;                  // 画像の取り込み設定（.meta の import.format。"bc7" / "bc3" / "bc1" / "bc5" / "none"、書いていなければ空）
        std::array<float, 4> sliceBorder{};  // 画像の 9 スライスの枠の幅（.meta の import.sliceBorder。左・上・右・下の px、書いていなければ 0）
        std::string lod;                     // モデルの取り込み設定（.meta の import.lod。"auto" / "on" / "off"、書いていなければ空）

        AssetInfo()
            : type(AssetType::Unknown)
            , lastModified(0)
        {
        }
    };
}
