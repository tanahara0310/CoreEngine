#include "pch.h"
#include "Editor/Project/CacheCleanup.h"

#ifdef CORE_EDITOR

#include "Editor/Project/AssetReferences.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Graphics/Asset/Derived/DerivedData.h"
#include "Graphics/Model/Derived/ModelDerivedData.h"
#include "Graphics/Shader/Cache/ShaderCacheStore.h"
#include "Graphics/Texture/Derived/TextureDerivedData.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <optional>
#include <thread>
#include <unordered_map>

namespace CoreEngine::Editor
{
    namespace
    {
        /// @brief 一度に名前を出すモデルの数
        constexpr size_t kMaxListedModels = 5;

        std::jthread g_thread;

        double ToMegabytes(uint64_t bytes)
        {
            return static_cast<double>(bytes) / (1024.0 * 1024.0);
        }

        /// @brief 派生データのファイル名の GUID（綴りのハッシュを名前にした物なら空）
        std::string GuidOf(const std::filesystem::path& derived)
        {
            const std::string name = Logger::GetInstance().PathToUtf8(derived.filename());
            const std::string guid = name.substr(0, name.find('.'));
            return guid.starts_with("path-") ? std::string() : guid;
        }

        /// @brief 元のファイルが Engine/Assets の下か
        bool IsEngineAsset(const std::filesystem::path& source)
        {
            const std::filesystem::path relative = ProjectPaths::MakeRelative(source);
            return !relative.empty() && relative.begin()->native() == L"Engine";
        }

        /// @brief プロジェクトから指されるアセットと、テクスチャを読む色空間
        struct References
        {
            std::map<std::wstring, AssetReferences::ReachedAsset> reached;          ///< たどり着いたアセット
            AssetReferences::TextureUsageMap usages;                                ///< 画像ごとに頼まれる色空間
            std::vector<std::filesystem::path> unloadedModels;                      ///< 派生データが無いモデル
            std::vector<std::wstring> unloadedFolders;                              ///< 派生データが無いモデルのフォルダのキー（末尾は /）
            std::unordered_map<std::string, std::filesystem::path> sourcesByGuid;   ///< GUID から元のファイル（テクスチャとモデル）
        };

        /// @brief プロジェクトのファイルから、指されるアセットをたどる（止められたら空を返す）
        std::optional<References> CollectReferences(std::stop_token stop)
        {
            References references;
            Logger& log = Logger::GetInstance();
            AssetDatabase& database = AssetDatabase::GetInstance();
            AssetReferences::ReferenceWalker walker(true);
            for (const AssetType type : { AssetType::Texture, AssetType::Model }) {
                for (const AssetInfo* info : database.GetAssetsOfType(type)) {
                    references.sourcesByGuid.emplace(info->guid, info->fullPath);
                    // Resources フォルダの中のアセットは、指されなくても使う物として扱う
                    if (AssetReferences::IsInResourcesFolder(info->fullPath)) {
                        walker.AddAsset(info->fullPath, info->type);
                    }
                }
            }

            const std::filesystem::path application = ProjectPaths::ProjectRoot() / "Application";
            for (const std::filesystem::path& file : AssetReferences::ListFiles(application / "Assets")) {
                if (stop.stop_requested()) {
                    return std::nullopt;
                }
                if (AssetReferences::MakeFileKey(file.extension()) == L".meta") {
                    continue;
                }
                const AssetInfo* info = database.FindAssetByPath(log.PathToUtf8(file));
                if (info && AssetReferences::IsLeafAsset(info->type)) {
                    continue;
                }
                walker.AddFile(file);
            }
            for (const std::filesystem::path& file : AssetReferences::ListFiles(application / "Config")) {
                if (stop.stop_requested()) {
                    return std::nullopt;
                }
                walker.AddFile(file);
            }

            // たどり着いたモデルのマテリアルが使うテクスチャ（派生データが既にある物だけ読む）
            AssetReferences::ModelTextureMap textures;
            for (const AssetReferences::ReachedAsset& model : walker.GetReachedModels()) {
                if (stop.stop_requested()) {
                    return std::nullopt;
                }
                textures.merge(AssetReferences::LoadModelTextures({ model }, nullptr, AssetReferences::ModelLoad::ExistingOnly));
                if (const auto found = textures.find(AssetReferences::MakeFileKey(model.fullPath));
                    found != textures.end() && !found->second.loaded) {
                    references.unloadedModels.push_back(model.fullPath);
                    references.unloadedFolders.push_back(AssetReferences::MakeFileKey(model.fullPath.parent_path()) + L"/");
                }
            }
            walker.AddModelTextures(textures);
            AssetReferences::AddModelUsages(textures, references.usages);
            AssetReferences::AddMaterialUsages(references.usages);
            references.reached = walker.GetReached();
            return references;
        }

        /// @brief 派生データ 1 つを残すか
        bool Keep(const DerivedData::IntermediateEntry& entry, const References& references, bool texture)
        {
            // GUID の名前の物は、いまその GUID を持つファイルを元とする（GUID がもう無ければ使われない）
            std::filesystem::path source = entry.source;
            if (const std::string guid = GuidOf(entry.path); !guid.empty()) {
                const auto found = references.sourcesByGuid.find(guid);
                if (found == references.sourcesByGuid.end()) {
                    return false;
                }
                source = found->second;
            }
            std::error_code ec;
            if (!std::filesystem::is_regular_file(source, ec)) {
                return false;
            }
            if (IsEngineAsset(source) || AssetReferences::IsInResourcesFolder(source)) {
                return true;
            }

            // 派生データが無いモデルと同じフォルダ（とその下）の画像は、全部の版を残す
            const std::wstring key = AssetReferences::MakeFileKey(source);
            if (texture && std::ranges::any_of(references.unloadedFolders,
                    [&key](const std::wstring& folder) { return key.starts_with(folder); })) {
                return true;
            }
            if (!references.reached.contains(key)) {
                return false;
            }
            if (!texture) {
                return true;
            }
            const std::optional<TextureColorSpace> colorSpace = TextureDerivedData::ColorSpaceOfIntermediate(entry.path);
            if (!colorSpace) {
                return true;
            }
            const auto usage = references.usages.find(key);
            return AssetReferences::ResolveColorSpaces(source,
                (usage != references.usages.end()) ? usage->second : AssetReferences::TextureUsage{}).Has(*colorSpace);
        }

        void Run(std::stop_token stop, std::filesystem::file_time_type startedAt)
        {
            ::SetThreadDescription(::GetCurrentThread(), L"CacheCleanup");
            Logger& log = Logger::GetInstance();
            const auto begin = std::chrono::steady_clock::now();

            // シェーダのキャッシュ
            const ShaderCacheStore::RemoveStats shaders = ShaderCacheStore::GetInstance().RemoveStale(startedAt, stop);
            if (shaders.files > 0) {
                log.Logf(LogLevel::INFO, LogCategory::Resource, "[キャッシュの片付け] シェーダ: もう当たらない {} 組（{:.1f} MB）を消しました",
                    shaders.files, ToMegabytes(shaders.bytes));
            }

            // 派生データ
            AssetDatabase& database = AssetDatabase::GetInstance();
            const uint64_t revision = database.GetRevision();
            const std::optional<References> references = CollectReferences(stop);
            if (!references || stop.stop_requested()) {
                return;
            }
            if (database.GetRevision() != revision) {
                log.Logf(LogLevel::INFO, LogCategory::Resource, "{}",
                    "[キャッシュの片付け] たどる途中でアセットの登録が変わったので、今回は派生データを消しません");
            } else {
                if (!references->unloadedModels.empty()) {
                    std::string names;
                    for (size_t i = 0; i < references->unloadedModels.size() && i < kMaxListedModels; ++i) {
                        names += (i > 0 ? "、" : "") + log.PathToUtf8(references->unloadedModels[i].filename());
                    }
                    log.Logf(LogLevel::INFO, LogCategory::Resource,
                        "[キャッシュの片付け] 変換していないモデルが {} 個あり（{} など）使うテクスチャが分からないので、同じフォルダの中の画像を残します",
                        references->unloadedModels.size(), names);
                }
                const DerivedData::CleanupStats textures = DerivedData::RemoveUnused(TextureDerivedData::kKind,
                    [&](const DerivedData::IntermediateEntry& entry) { return Keep(entry, *references, true); },
                    startedAt, stop);
                const DerivedData::CleanupStats meshes = DerivedData::RemoveUnused(ModelDerivedData::kKind,
                    [&](const DerivedData::IntermediateEntry& entry) { return Keep(entry, *references, false); },
                    startedAt, stop);
                if (textures.files + meshes.files > 0) {
                    log.Logf(LogLevel::INFO, LogCategory::Resource,
                        "[キャッシュの片付け] 使わない派生データを消しました: テクスチャ {} 個（{:.1f} MB）・モデル {} 個（{:.1f} MB）",
                        textures.files, ToMegabytes(textures.bytes), meshes.files, ToMegabytes(meshes.bytes));
                }
            }

            const DerivedData::CleanupStats packedTextures = DerivedData::CompressUncompressed(TextureDerivedData::kKind, stop);
            const DerivedData::CleanupStats packedMeshes = DerivedData::CompressUncompressed(ModelDerivedData::kKind, stop);
            if (packedTextures.files + packedMeshes.files > 0) {
                log.Logf(LogLevel::INFO, LogCategory::Resource,
                    "[キャッシュの片付け] 派生データを圧縮しました: テクスチャ {} 個・モデル {} 個（{:.1f} MB 減りました）",
                    packedTextures.files, packedMeshes.files, ToMegabytes(packedTextures.bytes + packedMeshes.bytes));
            }

            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
            log.Logf(LogLevel::INFO, LogCategory::Resource, "[キャッシュの片付け] 終わりました（{:.1f} 秒）", seconds);
        }
    }

    void CacheCleanup::Start()
    {
        Stop();
        const std::filesystem::file_time_type startedAt = std::filesystem::file_time_type::clock::now();
        g_thread = std::jthread([startedAt](std::stop_token stop) { Run(stop, startedAt); });
    }

    void CacheCleanup::Stop()
    {
        if (g_thread.joinable()) {
            g_thread.request_stop();
            g_thread.join();
        }
    }
}

#endif // CORE_EDITOR
