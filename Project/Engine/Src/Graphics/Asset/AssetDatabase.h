#pragma once
#include "AssetInfo.h"
#include "AssetType.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
#include <filesystem>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string_view>

namespace CoreEngine
{
    class ThreadPool;

    /// @brief アセットのファイルを GUID・名前・綴りで引く索引
    /// @note 検索は複数のスレッドから同時に呼べる（共有ロック）。登録・作り直し・終了は排他ロックで行う。
    class AssetDatabase
    {
    public:
        static AssetDatabase& GetInstance();

        /// @brief 初期化：プロジェクトの `Application/Assets` とエンジンの `Engine/Assets` をスキャン
        void Initialize();

        /// @brief 終了処理
        void Finalize();

        /// @brief ファイル名でアセットパスを検索
        /// @param name 検索キー（ファイル名・ステム。パスではなく照合用の名前）
        /// @return 見つかった絶対パス。見つからなければ空の path
        /// @note 戻り値を narrow 文字列に落とさないこと（ANSI と UTF-8 の取り違えを避けるため）
        std::filesystem::path FindAssetPath(const std::string& name) const;

        /// @brief ファイル名で、指定した種類のアセットパスだけを検索
        /// @param name 検索キー（ファイル名・ステム）
        /// @param type 探す種類（`AssetType::Unknown` なら種類を問わない）
        /// @return 見つかった絶対パス。見つからなければ空の path
        std::filesystem::path FindAssetPath(const std::string& name, AssetType type) const;

        /// @brief ファイルパスから GUID を取得
        std::string GetGUID(const std::filesystem::path& assetPath) const;

        /// @brief GUID でアセット情報を引く
        /// @return 見つからなければ nullptr
        const AssetInfo* FindAssetByGUID(const std::string& guid) const;

        /// @brief パスでアセット情報を引く
        /// @param path `Application/…` か `Engine/…` の綴り（`Application/Assets/` を省いたものも可）か絶対パス。UTF-8
        /// @return 見つからなければ nullptr
        const AssetInfo* FindAssetByPath(std::string_view path) const;

        /// @brief 画像の取り込み設定（.meta の import.colorSpace）を返す
        /// @param path FindAssetByPath と同じ書き方のパス（UTF-8）
        /// @return "srgb" / "linear" / "normal"。登録されていない・書いていなければ空
        /// @note ロードのワーカーから呼んでよい（ロックの中で写しを作って返す）
        std::string GetImportColorSpace(std::string_view path) const;

        /// @brief 画像の取り込み設定（.meta の import.format）を返す
        /// @param path FindAssetByPath と同じ書き方のパス（UTF-8）
        /// @return "bc7" / "bc3" / "bc1" / "bc5" / "none"。登録されていない・書いていなければ空
        /// @note ロードのワーカーから呼んでよい（ロックの中で写しを作って返す）
        std::string GetImportFormat(std::string_view path) const;

        /// @brief 画像の取り込み設定を .meta に書き、登録している情報も書き換える
        /// @param assetPath 画像の絶対パス
        /// @param colorSpace "srgb" / "linear" / "normal" / 空（頼まれた色空間で読む）
        /// @param format "bc7" / "bc3" / "bc1" / "bc5" / "none" / 空（既定の形式）
        /// @return 書けたら true
        /// @note 読み込み済みのテクスチャは作り直さない（次に読み込むときに新しい設定で変換する）
        bool SetImportSettings(const std::filesystem::path& assetPath, const std::string& colorSpace, const std::string& format);

        /// @brief モデルの取り込み設定（.meta の import.lod）を返す
        /// @param path FindAssetByPath と同じ書き方のパス（UTF-8）
        /// @return "auto" / "on" / "off"。登録されていない・書いていなければ空
        /// @note ロードのワーカーから呼んでよい（ロックの中で写しを作って返す）
        std::string GetImportLod(std::string_view path) const;

        /// @brief モデルの LOD を作るかを .meta に書き、登録している情報も書き換える
        /// @param lod "auto" / "on" / "off" / 空（auto）
        /// @return 書けたら true
        /// @note 読み込み済みのモデルは作り直さない（次に読み込むときに新しい設定で変換する）
        bool SetImportLod(const std::filesystem::path& assetPath, const std::string& lod);

        /// @brief 画像の 9 スライスの枠の幅（.meta の import.sliceBorder。左・上・右・下の px）を返す
        /// @param path FindAssetByPath と同じ書き方のパス（UTF-8）
        /// @return 登録されていない・書いていなければすべて 0
        std::array<float, 4> GetSliceBorder(std::string_view path) const;

        /// @brief 画像の 9 スライスの枠の幅を .meta に書き、登録している情報も書き換える
        /// @param assetPath 画像の絶対パス
        /// @return 書けたら true
        bool SetSliceBorder(const std::filesystem::path& assetPath, const std::array<float, 4>& border);

        /// @brief 9 スライスの枠の幅を書き換えるたびに進む番号（使う側が読み直す合図）
        uint32_t GetSliceBorderRevision() const { return sliceBorderRevision_.load(std::memory_order_relaxed); }

        /// @brief 指定した種類のアセット情報を相対パス順に返す
        std::vector<const AssetInfo*> GetAssetsOfType(AssetType type) const;

        /// @brief ファイルを 1 件登録する（登録済みならその情報を返す）
        /// @param assetPath `Application/…` か `Engine/…` の綴りか絶対パス
        /// @return 登録できない種類・存在しないファイル・根の外のファイルなら nullptr
        const AssetInfo* ImportAsset(const std::filesystem::path& assetPath);

        /// @brief 登録内容が変わるたびに進む番号
        uint64_t GetRevision() const noexcept { return revision_.load(std::memory_order_relaxed); }

        /// @brief アセットの再スキャン
        void Refresh();

        /// @brief テクスチャキャッシュフォルダのパス取得
        std::filesystem::path GetTextureCachePath() const;

        /// @brief GUID からキャッシュファイルパスを生成
        std::filesystem::path GetCachedTexturePath(const std::string& guid, const std::string& extension = ".dds") const;

        /// @brief シェーダーファイルが存在するディレクトリ一覧を、重複なしでパスの順に返す
        std::vector<std::filesystem::path> GetShaderIncludeDirectories() const;

    private:
        AssetDatabase() = default;
        ~AssetDatabase() = default;
        AssetDatabase(const AssetDatabase&) = delete;
        AssetDatabase& operator=(const AssetDatabase&) = delete;

        /// @brief ファイル1件分の AssetInfo を構築する（スレッドセーフ）
        std::optional<AssetInfo> BuildAssetInfo(
            const std::filesystem::path& assetPath,
            const std::string& category) const;

        /// @brief 構築済みの AssetInfo を内部インデックスに登録する
        /// @note 呼ぶ側が排他ロックを持っていること
        void MergeAssetInfo(AssetInfo&& info);

        /// @brief クック済みの DDS と .cmesh（`Application/Cooked`・`Engine/Cooked`）から、元の画像とモデルを登録する
        /// @details 書き出したゲームは元の画像とモデルのファイルを持たないので、元のファイルの綴り・名前・GUID（残してある .meta）で
        ///          引けるようにする。元のファイルが登録済みならそちらを使う。
        void RegisterCookedAssets();

        /// @brief GUID でアセット情報を引く（呼ぶ側がロックを持っていること）
        const AssetInfo* FindByGUIDUnlocked(const std::string& guid) const;

        /// @brief パスでアセット情報を引く（呼ぶ側がロックを持っていること）
        const AssetInfo* FindByPathUnlocked(std::string_view path) const;

        static AssetType GetAssetType(const std::filesystem::path& path);
        static uint64_t GetFileLastModified(const std::filesystem::path& path);
        std::filesystem::path GetLibraryPath() const;

        // GUID -> AssetInfo のマップ
        std::unordered_map<std::string, AssetInfo> assetsByGUID_;

        // ファイル名 -> GUIDs のマップ（同名ファイル対応）
        std::unordered_map<std::string, std::vector<std::string>> assetsByName_;

        // 綴り（区切りは '/'、ASCII の英字は小文字）-> GUID のマップ
        std::unordered_map<std::string, std::string> guidsByPath_;

        // カテゴリ別の優先順位（Application > Engine など）
        std::unordered_map<std::string, int> categoryPriority_;

        bool initialized_ = false;

        // 登録内容が変わるたびに進む番号
        std::atomic<uint64_t> revision_{ 0 };

        // 索引の 4 つの表（assetsByGUID_ など）を守るロック
        mutable std::shared_mutex mutex_;
        std::atomic<uint32_t> sliceBorderRevision_{ 0 };

        // 並列スキャン用スレッドプール（初回スキャン時に生成、完了後解放）
        std::unique_ptr<ThreadPool> threadPool_;
    };
}
