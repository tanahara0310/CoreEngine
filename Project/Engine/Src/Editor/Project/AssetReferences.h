#pragma once

#ifdef CORE_EDITOR

#include "Graphics/Asset/AssetType.h"
#include "Graphics/Texture/TextureColorSpace.h"

#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace CoreEngine
{
    class ThreadPool;
}

namespace CoreEngine::Editor
{
    /// @brief プロジェクトのファイルから、それが指すアセットをたどる部品
    /// @details JSON（`{"guid", "path"}` の組と文字列）・スクリプトの文字列リテラル・CSV とテキストのセルを引く。
    ///          モデルのマテリアルが使うテクスチャと、テクスチャを読む色空間も決める（解き方は実行時と同じ）。
    namespace AssetReferences
    {
        /// @brief パスを照合用のキーにする（正規化して小文字・区切りは /）
        std::wstring MakeFileKey(const std::filesystem::path& path);

        /// @brief ほかのファイルを指さない重いアセット（モデル・テクスチャ・音）か
        bool IsLeafAsset(AssetType type);

        /// @brief Application/Assets の下の Resources という名前のフォルダの中か
        /// @details スクリプトが組み立てた名前で読むアセットを置く場所。どこからも指されなくても使う物として扱う
        bool IsInResourcesFolder(const std::filesystem::path& file);

        /// @brief フォルダの下のファイルを全部挙げる（skip のキーのフォルダの中は見ない）
        std::vector<std::filesystem::path> ListFiles(const std::filesystem::path& folder,
            const std::set<std::wstring>& skip = {});

        /// @brief スクリプトの文字列リテラルを集める（コメントの中は除く）
        void CollectLiterals(const std::string& source, std::set<std::string>& out);

        /// @brief たどり着いたアセット 1 つ
        struct ReachedAsset
        {
            std::filesystem::path fullPath;      ///< 絶対パス
            AssetType type = AssetType::Unknown; ///< 種類
        };

        /// @brief モデルのマテリアルが使うテクスチャ 1 枚
        struct ModelTexture
        {
            ReachedAsset asset;                                     ///< 登録されていなければ種類は Unknown
            TextureColorSpace colorSpace = TextureColorSpace::SRGB; ///< マテリアルの差し込み口が頼む色空間
        };

        /// @brief モデル 1 つのマテリアルが使うテクスチャ
        struct ModelTextures
        {
            bool loaded = false; ///< モデルの派生データを読めたか
            std::vector<ModelTexture> textures;
        };

        /// @brief モデルのキー（MakeFileKey）から、そのモデルのテクスチャ
        using ModelTextureMap = std::map<std::wstring, ModelTextures>;

        /// @brief モデルの派生データの読み方
        enum class ModelLoad
        {
            ImportIfNeeded, ///< 無いか古ければ作り直してから読む
            ExistingOnly,   ///< 既にある物だけ読む（元のファイルや設定に合わない古い物も読む）
        };

        /// @brief モデルのマテリアルが使うテクスチャを読む
        /// @param pool 並べて読むスレッドプール（nullptr なら呼んだスレッドで順に読む）
        ModelTextureMap LoadModelTextures(const std::vector<ReachedAsset>& models, ThreadPool* pool, ModelLoad load);

        /// @brief ファイルから、そのファイルが指す重いアセット（IsLeafAsset）をたどる
        class ReferenceWalker
        {
        public:
            /// @param loose ファイル名だけの文字列も引く（false なら `{"guid", "path"}` と `/` を含むパスだけ引く）
            explicit ReferenceWalker(bool loose) : loose_(loose) {}

            /// @brief ファイル 1 つの中から、指すアセットを集める（JSON・スクリプト・CSV・.txt のほかは見ない）
            void AddFile(const std::filesystem::path& file);

            /// @brief 文字列 1 つをアセットのパスか名前として引く
            void AddString(const std::string& text);

            /// @brief アセットを足す（IsLeafAsset の種類だけ）
            void AddAsset(const std::filesystem::path& fullPath, AssetType type);

            /// @brief たどり着いたモデルが使うテクスチャを足す
            void AddModelTextures(const ModelTextureMap& textures);

            /// @brief たどり着いたアセット（キーは MakeFileKey）
            const std::map<std::wstring, ReachedAsset>& GetReached() const { return reached_; }

            /// @brief たどり着いたモデル
            std::vector<ReachedAsset> GetReachedModels() const;

        private:
            bool loose_ = false;
            std::map<std::wstring, ReachedAsset> reached_;
        };

        /// @brief 画像を読む色空間の集まり
        struct TextureUsage
        {
            bool srgb = false;
            bool linear = false;
            bool normal = false;

            /// @brief その色空間を足す
            void Mark(TextureColorSpace colorSpace);

            /// @brief その色空間を含むか
            bool Has(TextureColorSpace colorSpace) const;
        };

        /// @brief 画像のキー（MakeFileKey）から、モデル・.mat・地形の材質・デカール・シェーダーグラフが頼む色空間
        using TextureUsageMap = std::unordered_map<std::wstring, TextureUsage>;

        /// @brief モデルのマテリアルが頼む色空間を足す
        void AddModelUsages(const ModelTextureMap& models, TextureUsageMap& usages);

        /// @brief 登録されている .mat・地形の材質・デカール・シェーダーグラフ（テクスチャのプロパティの既定値）が頼む色空間を足す
        void AddMaterialUsages(TextureUsageMap& usages);

        /// @brief 頼まれた色空間から、実行時に読む版（取り込み設定を当てた後の色空間）を決める
        /// @param source 画像の絶対パス
        /// @param requested 使う側が頼む色空間（どれも無ければ sRGB として扱う）
        TextureUsage ResolveColorSpaces(const std::filesystem::path& source, const TextureUsage& requested);
    }
}

#endif // CORE_EDITOR
