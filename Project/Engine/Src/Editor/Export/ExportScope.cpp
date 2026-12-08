#include "pch.h"
#include "Editor/Export/ExportScope.h"

#ifdef CORE_EDITOR

#include "Editor/Project/AssetReferences.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Utility/File/ReadFileText.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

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
        if (excludedScenes.empty()) {
            return scope;
        }
        Logger& log = Logger::GetInstance();
        AssetDatabase& database = AssetDatabase::GetInstance();
        const std::filesystem::path assets = ProjectPaths::ProjectRoot() / "Application" / "Assets";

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

        // 書き出すもの（外すシーンと、書き出さずに済ませられるアセットと .meta のほか全部）から指す先は残す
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

        // 候補のうち、残す側がたどり着かない Application のアセットを書き出さない
        const std::wstring applicationKey = MakeFileKey(assets) + L"/";
        for (const auto& [key, asset] : candidates.GetReached()) {
            if (kept.GetReached().contains(key) || !key.starts_with(applicationKey)) {
                continue;
            }
            scope.excludedFiles_.insert(key);
            scope.excludedFiles_.insert(key + L".meta");
            switch (asset.type) {
            case AssetType::Model:   ++scope.excludedModels_; break;
            case AssetType::Texture: ++scope.excludedTextures_; break;
            case AssetType::Audio:   ++scope.excludedAudio_; break;
            default: break;
            }
        }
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
