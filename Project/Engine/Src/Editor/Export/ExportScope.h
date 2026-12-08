#pragma once

#ifdef CORE_EDITOR

#include "Graphics/Asset/AssetType.h"

#include <filesystem>
#include <set>
#include <string>
#include <vector>

namespace CoreEngine
{
    class ThreadPool;
}

namespace CoreEngine::Editor
{
    /// @brief ゲームの書き出しに入れないファイル
    /// @details 外したシーンのフォルダと、書き出すもの（残るシーン・プレハブ・マテリアル・シェーダーグラフ・データ・設定・
    ///          スクリプトの文字列）のどれからも指されない Application のモデル・テクスチャ・音（と、その .meta）。
    ///          指されるモデルのマテリアルが使うテクスチャは書き出す。Resources という名前のフォルダの中のアセットと、
    ///          Engine/Assets は全部書き出す。指されるモデルを変換できなかったときは、そのモデルと同じフォルダ（とその下）の
    ///          テクスチャを書き出す。
    class ExportScope
    {
    public:
        /// @brief 書き出さないアセット 1 つ
        struct ExcludedAsset
        {
            std::string relative;                ///< 綴り（`Application/Assets/…`。UTF-8）
            AssetType type = AssetType::Unknown; ///< 種類
        };

        /// @brief 外すシーンと指されるアセットから、書き出さないファイルを決める（別のスレッドで呼んでよい）
        /// @param excludedScenes 外すシーンの名前
        /// @param pool モデルのマテリアルを並べて読むスレッドプール
        static ExportScope Build(const std::vector<std::string>& excludedScenes, ThreadPool& pool);

        /// @brief そのファイルを書き出すか
        /// @param file 絶対パス
        bool Includes(const std::filesystem::path& file) const;

        /// @brief 外したシーンだけが使うので書き出さないモデルの数
        int GetExcludedModelCount() const { return excludedModels_; }

        /// @brief 外したシーンだけが使うので書き出さないテクスチャの数
        int GetExcludedTextureCount() const { return excludedTextures_; }

        /// @brief 外したシーンだけが使うので書き出さない音の数
        int GetExcludedAudioCount() const { return excludedAudio_; }

        /// @brief どこからも指されないので書き出さないアセット（綴りの順）
        const std::vector<ExcludedAsset>& GetUnusedAssets() const { return unusedAssets_; }

        /// @brief スクリプト（エディタ用を除く）に書いてある文字列を全部集める
        static std::set<std::string> CollectScriptStrings();

    private:
        std::set<std::wstring> excludedFiles_; ///< 書き出さないファイルのキー
        int excludedModels_ = 0;
        int excludedTextures_ = 0;
        int excludedAudio_ = 0;
        std::vector<ExcludedAsset> unusedAssets_;
    };
}

#endif // CORE_EDITOR
