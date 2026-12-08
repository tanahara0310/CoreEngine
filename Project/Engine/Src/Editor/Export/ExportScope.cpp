#include "pch.h"
#include "Editor/Export/ExportScope.h"

#ifdef CORE_EDITOR

#include "Editor/Project/AssetReferences.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Utility/File/ReadFileText.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#include <algorithm>
#include <map>

namespace CoreEngine::Editor
{
    namespace
    {
        using AssetReferences::MakeFileKey;

        /// @brief エディタだけで読むスクリプトのフォルダ
        std::filesystem::path EditorScriptsFolder()
        {
            return ProjectPaths::ProjectRoot() / "Application" / "Assets" / "Scripts" / "Editor";
        }
    }

    ExportScope ExportScope::Build(const std::vector<std::string>& excludedScenes, ThreadPool& pool)
    {
        ExportScope scope;
        Logger& log = Logger::GetInstance();
        AssetDatabase& database = AssetDatabase::GetInstance();
        const std::filesystem::path assets = ProjectPaths::ProjectRoot() / "Application" / "Assets";
        const std::wstring applicationKey = MakeFileKey(assets) + L"/";

        // 外すシーンのフォルダのファイルは書き出さず、そこから指す先を候補にする
        std::set<std::wstring> skipFolders{ MakeFileKey(EditorScriptsFolder()) };
        AssetReferences::ReferenceWalker candidates(false);
        for (const std::string& scene : excludedScenes) {
            const std::filesystem::path folder = assets / "Scenes" / log.Utf8ToPath(scene);
            std::error_code ec;
            if (scene.empty() || !std::filesystem::is_directory(folder, ec)) {
                continue;
            }
            skipFolders.insert(MakeFileKey(folder));
            for (const std::filesystem::path& file : AssetReferences::ListFiles(folder)) {
                scope.excludedFiles_.insert(MakeFileKey(file));
                candidates.AddFile(file);
            }
        }

        // 書き出すもの（外すシーンと、モデル・テクスチャ・音と .meta のほか全部）から指す先は残す
        AssetReferences::ReferenceWalker kept(true);
        for (const std::filesystem::path& file : AssetReferences::ListFiles(assets, skipFolders)) {
            if (MakeFileKey(file.extension()) == L".meta") {
                continue;
            }
            const AssetInfo* info = database.FindAssetByPath(log.PathToUtf8(file));
            if (info && AssetReferences::IsLeafAsset(info->type)) {
                continue;
            }
            kept.AddFile(file);
        }
        for (const std::filesystem::path& file : AssetReferences::ListFiles(ProjectPaths::ProjectRoot() / "Application" / "Config")) {
            kept.AddFile(file);
        }

        // Application のモデル・テクスチャ・音（Resources フォルダの中の物は指されなくても残す）
        std::vector<AssetReferences::ReachedAsset> leaves;
        for (const AssetType type : { AssetType::Model, AssetType::Texture, AssetType::Audio }) {
            for (const AssetInfo* info : database.GetAssetsOfType(type)) {
                if (MakeFileKey(info->fullPath).starts_with(applicationKey)) {
                    leaves.push_back({ info->fullPath, info->type });
                }
            }
        }
        for (const AssetReferences::ReachedAsset& leaf : leaves) {
            if (AssetReferences::IsInResourcesFolder(leaf.fullPath)) {
                kept.AddAsset(leaf.fullPath, leaf.type);
            }
        }

        // 候補と残す側のモデルが使うテクスチャも、それぞれの側へ足す
        std::map<std::wstring, AssetReferences::ReachedAsset> models;
        for (const AssetReferences::ReferenceWalker* walker : { &candidates, &kept }) {
            for (const AssetReferences::ReachedAsset& model : walker->GetReachedModels()) {
                models.try_emplace(MakeFileKey(model.fullPath), model);
            }
        }
        std::vector<AssetReferences::ReachedAsset> modelList;
        modelList.reserve(models.size());
        for (const auto& [key, model] : models) {
            modelList.push_back(model);
        }
        const AssetReferences::ModelTextureMap textures =
            AssetReferences::LoadModelTextures(modelList, &pool, AssetReferences::ModelLoad::ImportIfNeeded);
        candidates.AddModelTextures(textures);
        kept.AddModelTextures(textures);

        // 残す側のモデルで変換できなかった物は、同じフォルダ（とその下）のテクスチャを残す
        std::vector<std::wstring> unloadedFolders;
        for (const AssetReferences::ReachedAsset& model : kept.GetReachedModels()) {
            const auto found = textures.find(MakeFileKey(model.fullPath));
            if (found != textures.end() && !found->second.loaded) {
                unloadedFolders.push_back(MakeFileKey(model.fullPath.parent_path()) + L"/");
            }
        }

        // 残す側がたどり着かない Application のアセットを書き出さない
        for (const AssetReferences::ReachedAsset& leaf : leaves) {
            const std::wstring key = MakeFileKey(leaf.fullPath);
            if (kept.GetReached().contains(key)) {
                continue;
            }
            if (leaf.type == AssetType::Texture && std::ranges::any_of(unloadedFolders,
                    [&key](const std::wstring& folder) { return key.starts_with(folder); })) {
                continue;
            }
            const bool inExcludedFolder = scope.excludedFiles_.contains(key);
            scope.excludedFiles_.insert(key);
            scope.excludedFiles_.insert(key + L".meta");
            if (candidates.GetReached().contains(key)) {
                switch (leaf.type) {
                case AssetType::Model:   ++scope.excludedModels_; break;
                case AssetType::Texture: ++scope.excludedTextures_; break;
                case AssetType::Audio:   ++scope.excludedAudio_; break;
                default: break;
                }
            } else if (!inExcludedFolder) {
                scope.unusedAssets_.push_back({ log.PathToUtf8(ProjectPaths::MakeRelative(leaf.fullPath).generic_wstring()), leaf.type });
            }
        }
        std::ranges::sort(scope.unusedAssets_, {}, &ExcludedAsset::relative);
        return scope;
    }

    bool ExportScope::Includes(const std::filesystem::path& file) const
    {
        return excludedFiles_.empty() || !excludedFiles_.contains(MakeFileKey(file));
    }

    std::set<std::string> ExportScope::CollectScriptStrings()
    {
        std::set<std::string> strings;
        const std::set<std::wstring> skip{ MakeFileKey(EditorScriptsFolder()) };
        for (const std::filesystem::path& file : AssetReferences::ListFiles(ProjectPaths::ProjectRoot() / "Application" / "Assets", skip)) {
            if (MakeFileKey(file.extension()) == L".as") {
                AssetReferences::CollectLiterals(ReadFileText(file), strings);
            }
        }
        return strings;
    }
}

#endif // CORE_EDITOR
