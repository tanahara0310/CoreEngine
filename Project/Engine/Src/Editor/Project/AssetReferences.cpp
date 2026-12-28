#include "pch.h"
#include "Editor/Project/AssetReferences.h"

#ifdef CORE_EDITOR

#include "Graphics/Asset/AssetDatabase.h"
#include "Graphics/Asset/AssetRef.h"
#include "Graphics/Decal/DecalDocument.h"
#include "Graphics/Material/ShaderMaterial.h"
#include "Graphics/Model/Derived/ModelDerivedData.h"
#include "Graphics/Terrain/TerrainSurface.h"
#include "Graphics/Texture/Path/TexturePathResolver.h"
#include "Threading/ThreadPool.h"
#include "Utility/File/ReadFileText.h"
#include "Utility/JsonManager/JsonManager.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#include <cwctype>
#include <future>

namespace CoreEngine::Editor
{
    namespace
    {
        /// @brief パスとして引く文字列の長さの上限
        constexpr size_t kMaxPathLength = 259;

        /// @brief 拡張子を小文字で返す
        std::wstring LowerExtension(const std::filesystem::path& path)
        {
            return AssetReferences::MakeFileKey(path.extension());
        }

        /// @brief 中身が JSON で、アセットを指しうるファイルか
        bool IsJsonFile(const std::filesystem::path& path)
        {
            const std::wstring extension = LowerExtension(path);
            return extension == L".json" || extension == L".prefab" || extension == L".mat" ||
                extension == L".physmat" || extension == L".waterprofile" || extension == L".animator" ||
                extension == L".shadergraph" || extension == L".shadersubgraph" || extension == L".terrain" ||
                extension == L".terrainmat" || extension == L".scatter" || extension == L".vfx" ||
                extension == L".decal";
        }

        /// @brief CSV のセルを文字列として集める
        void CollectCsvCells(const std::string& source, std::set<std::string>& out)
        {
            std::string cell;
            for (const char c : source) {
                if (c == ',' || c == '\n' || c == '\r' || c == '\t') {
                    if (!cell.empty()) {
                        out.insert(cell);
                        cell.clear();
                    }
                } else if (c != '"') {
                    cell += c;
                }
            }
            if (!cell.empty()) {
                out.insert(cell);
            }
        }

        /// @brief JSON の中の `{"guid", "path"}` の組と文字列を引く
        void WalkJson(const json& node, AssetReferences::ReferenceWalker& walker)
        {
            if (node.is_object()) {
                const auto guid = node.find("guid");
                const auto path = node.find("path");
                const bool hasGuid = guid != node.end() && guid->is_string();
                const bool hasPath = path != node.end() && path->is_string();
                if (hasGuid || hasPath) {
                    Reflection::AssetRefValue value;
                    value.guid = hasGuid ? guid->get<std::string>() : std::string();
                    value.path = hasPath ? path->get<std::string>() : std::string();
                    if (const AssetInfo* info = ResolveAssetRef(value)) {
                        walker.AddAsset(info->fullPath, info->type);
                        return;
                    }
                }
                for (const auto& item : node.items()) {
                    WalkJson(item.value(), walker);
                }
            } else if (node.is_array()) {
                for (const json& item : node) {
                    WalkJson(item, walker);
                }
            } else if (node.is_string()) {
                walker.AddString(node.get_ref<const std::string&>());
            }
        }

        /// @brief モデル 1 つの派生データを読み、マテリアルが使うテクスチャを並べる
        AssetReferences::ModelTextures ReadModelTextures(const std::filesystem::path& model, AssetReferences::ModelLoad load)
        {
            AssetReferences::ModelTextures result;
            MeshAsset asset;
            const bool loaded = (load == AssetReferences::ModelLoad::ExistingOnly)
                ? ModelDerivedData::LoadExisting(model, asset)
                : ModelDerivedData::Load(model, asset);
            if (!loaded) {
                return result;
            }
            result.loaded = true;

            const TexturePathResolver resolver;
            AssetDatabase& database = AssetDatabase::GetInstance();
            Logger& log = Logger::GetInstance();
            const auto add = [&](const std::string& texture, TextureColorSpace colorSpace) {
                if (texture.empty()) {
                    return;
                }
                AssetReferences::ModelTexture entry;
                entry.asset.fullPath = resolver.ResolveAssetPath(texture);
                entry.colorSpace = colorSpace;
                if (const AssetInfo* info = database.FindAssetByPath(log.PathToUtf8(entry.asset.fullPath))) {
                    entry.asset = { info->fullPath, info->type };
                }
                result.textures.push_back(std::move(entry));
            };
            for (const MaterialAsset& material : asset.model.materials) {
                add(material.baseColorTexture, TextureColorSpace::SRGB);
                add(material.emissiveTexture, TextureColorSpace::SRGB);
                add(material.metallicRoughnessTexture, TextureColorSpace::Linear);
                add(material.normalTexture, TextureColorSpace::Normal);
                add(material.occlusionTexture, TextureColorSpace::Linear);
            }
            return result;
        }
    }

    std::wstring AssetReferences::MakeFileKey(const std::filesystem::path& path)
    {
        std::wstring key = path.lexically_normal().generic_wstring();
        for (wchar_t& c : key) {
            c = static_cast<wchar_t>(std::towlower(c));
        }
        return key;
    }

    bool AssetReferences::IsLeafAsset(AssetType type)
    {
        return type == AssetType::Model || type == AssetType::Texture || type == AssetType::Audio;
    }

    bool AssetReferences::IsInResourcesFolder(const std::filesystem::path& file)
    {
        const std::filesystem::path relative = ProjectPaths::MakeRelative(file).parent_path();
        auto it = relative.begin();
        if (it == relative.end() || MakeFileKey(*it) != L"application" ||
            ++it == relative.end() || MakeFileKey(*it) != L"assets") {
            return false;
        }
        for (++it; it != relative.end(); ++it) {
            if (MakeFileKey(*it) == L"resources") {
                return true;
            }
        }
        return false;
    }

    std::vector<std::filesystem::path> AssetReferences::ListFiles(const std::filesystem::path& folder,
        const std::set<std::wstring>& skip)
    {
        std::vector<std::filesystem::path> files;
        std::error_code ec;
        std::filesystem::recursive_directory_iterator it(folder, ec);
        for (; !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
            if (it->is_directory(ec)) {
                if (skip.contains(MakeFileKey(it->path()))) {
                    it.disable_recursion_pending();
                }
                continue;
            }
            if (it->is_regular_file(ec)) {
                files.push_back(it->path());
            }
        }
        return files;
    }

    void AssetReferences::CollectLiterals(const std::string& source, std::set<std::string>& out)
    {
        const size_t n = source.size();
        size_t i = 0;
        while (i < n) {
            const char c = source[i];
            if (c == '/' && i + 1 < n && source[i + 1] == '/') {
                i = source.find('\n', i);
                if (i == std::string::npos) {
                    break;
                }
                continue;
            }
            if (c == '/' && i + 1 < n && source[i + 1] == '*') {
                i = source.find("*/", i + 2);
                if (i == std::string::npos) {
                    break;
                }
                i += 2;
                continue;
            }
            if (source.compare(i, 3, "\"\"\"") == 0) {
                const size_t end = source.find("\"\"\"", i + 3);
                if (end == std::string::npos) {
                    break;
                }
                out.insert(source.substr(i + 3, end - i - 3));
                i = end + 3;
                continue;
            }
            if (c == '"' || c == '\'') {
                std::string text;
                ++i;
                while (i < n && source[i] != c && source[i] != '\n') {
                    if (source[i] == '\\' && i + 1 < n) {
                        text += source[i + 1];
                        i += 2;
                        continue;
                    }
                    text += source[i++];
                }
                ++i;
                if (!text.empty()) {
                    out.insert(std::move(text));
                }
                continue;
            }
            ++i;
        }
    }

    AssetReferences::ModelTextureMap AssetReferences::LoadModelTextures(const std::vector<ReachedAsset>& models,
        ThreadPool* pool, ModelLoad load)
    {
        std::vector<ModelTextures> textures(models.size());
        if (pool) {
            std::vector<std::future<void>> futures;
            futures.reserve(models.size());
            for (size_t i = 0; i < models.size(); ++i) {
                futures.push_back(pool->Submit("AssetReferences", [&models, &textures, load, i] {
                    textures[i] = ReadModelTextures(models[i].fullPath, load);
                }));
            }
            for (std::future<void>& future : futures) {
                pool->Wait(future);
            }
        } else {
            for (size_t i = 0; i < models.size(); ++i) {
                textures[i] = ReadModelTextures(models[i].fullPath, load);
            }
        }

        ModelTextureMap result;
        for (size_t i = 0; i < models.size(); ++i) {
            result.emplace(MakeFileKey(models[i].fullPath), std::move(textures[i]));
        }
        return result;
    }

    void AssetReferences::ReferenceWalker::AddFile(const std::filesystem::path& file)
    {
        if (IsJsonFile(file)) {
            const json root = JsonManager::ParseFile(file);
            if (!root.is_discarded()) {
                WalkJson(root, *this);
            }
            return;
        }
        const std::wstring extension = LowerExtension(file);
        std::set<std::string> strings;
        if (extension == L".as") {
            CollectLiterals(ReadFileText(file), strings);
        } else if (extension == L".csv" || extension == L".txt") {
            CollectCsvCells(ReadFileText(file), strings);
        }
        for (const std::string& text : strings) {
            AddString(text);
        }
    }

    void AssetReferences::ReferenceWalker::AddString(const std::string& text)
    {
        if (text.empty() || text.size() > kMaxPathLength) {
            return;
        }
        if (!loose_ && text.find_first_of("/\\") == std::string::npos) {
            return;
        }
        if (const AssetInfo* info = FindAssetInfo(text)) {
            AddAsset(info->fullPath, info->type);
        }
    }

    void AssetReferences::ReferenceWalker::AddAsset(const std::filesystem::path& fullPath, AssetType type)
    {
        if (IsLeafAsset(type)) {
            reached_.try_emplace(MakeFileKey(fullPath), ReachedAsset{ fullPath, type });
        }
    }

    void AssetReferences::ReferenceWalker::AddModelTextures(const ModelTextureMap& textures)
    {
        for (const ReachedAsset& model : GetReachedModels()) {
            const auto found = textures.find(MakeFileKey(model.fullPath));
            if (found == textures.end()) {
                continue;
            }
            for (const ModelTexture& texture : found->second.textures) {
                AddAsset(texture.asset.fullPath, texture.asset.type);
            }
        }
    }

    std::vector<AssetReferences::ReachedAsset> AssetReferences::ReferenceWalker::GetReachedModels() const
    {
        std::vector<ReachedAsset> models;
        for (const auto& [key, asset] : reached_) {
            if (asset.type == AssetType::Model) {
                models.push_back(asset);
            }
        }
        return models;
    }

    void AssetReferences::TextureUsage::Mark(TextureColorSpace colorSpace)
    {
        switch (colorSpace) {
        case TextureColorSpace::Linear: linear = true; break;
        case TextureColorSpace::Normal: normal = true; break;
        default: srgb = true; break;
        }
    }

    bool AssetReferences::TextureUsage::Has(TextureColorSpace colorSpace) const
    {
        switch (colorSpace) {
        case TextureColorSpace::Linear: return linear;
        case TextureColorSpace::Normal: return normal;
        default: return srgb;
        }
    }

    void AssetReferences::AddModelUsages(const ModelTextureMap& models, TextureUsageMap& usages)
    {
        for (const auto& [key, model] : models) {
            for (const ModelTexture& texture : model.textures) {
                usages[MakeFileKey(texture.asset.fullPath)].Mark(texture.colorSpace);
            }
        }
    }

    void AssetReferences::AddMaterialUsages(TextureUsageMap& usages)
    {
        const TexturePathResolver resolver;
        const auto markAs = [&](const std::string& texture, TextureColorSpace colorSpace) {
            if (!texture.empty()) {
                usages[MakeFileKey(resolver.ResolveAssetPath(texture))].Mark(colorSpace);
            }
        };
        const auto mark = [&](const std::string& texture, bool linear) {
            markAs(texture, linear ? TextureColorSpace::Linear : TextureColorSpace::SRGB);
        };
        AssetDatabase& database = AssetDatabase::GetInstance();

        std::vector<std::filesystem::path> materials;
        for (const AssetInfo* material : database.GetAssetsOfType(AssetType::Material)) {
            materials.push_back(material->fullPath);
        }
        std::vector<MaterialTexture> textures;
        for (const std::filesystem::path& material : materials) {
            if (material.extension() != ".mat" || !ShaderMaterial::ReadTextures(material, textures)) {
                continue;
            }
            for (const MaterialTexture& texture : textures) {
                mark(texture.path, texture.linear);
            }
        }

        // 地形の材質の画像（色は sRGB、法線は法線、ほかはリニア）
        std::vector<std::filesystem::path> terrainMaterials;
        for (const AssetInfo* material : database.GetAssetsOfType(AssetType::TerrainMaterial)) {
            terrainMaterials.push_back(material->fullPath);
        }
        for (const std::filesystem::path& path : terrainMaterials) {
            const TerrainMaterial material = TerrainMaterial::FromJson(JsonManager::ParseFile(path));
            mark(material.albedo, false);
            markAs(material.normal, TextureColorSpace::Normal);
            mark(material.roughnessMap, true);
            mark(material.occlusion, true);
            mark(material.height, true);
        }

        // デカールの画像（色と発光は sRGB、法線は法線、ほかはリニア）
        std::vector<std::filesystem::path> decals;
        for (const AssetInfo* decal : database.GetAssetsOfType(AssetType::Decal)) {
            decals.push_back(decal->fullPath);
        }
        for (const std::filesystem::path& path : decals) {
            DecalDocument decal;
            if (!DecalDocument::LoadFile(Logger::GetInstance().PathToUtf8(path), decal)) {
                continue;
            }
            mark(decal.colorTexture.GetPath(), false);
            mark(decal.opacityTexture.GetPath(), true);
            markAs(decal.normalTexture.GetPath(), TextureColorSpace::Normal);
            mark(decal.surfaceTexture.GetPath(), true);
            mark(decal.emissiveTexture.GetPath(), false);
        }

        // シェーダーグラフのテクスチャのプロパティの既定値
        std::vector<std::filesystem::path> graphs;
        for (const AssetInfo* graph : database.GetAssetsOfType(AssetType::ShaderGraph)) {
            graphs.push_back(graph->fullPath);
        }
        for (const std::filesystem::path& graph : graphs) {
            const json root = JsonManager::ParseFile(graph);
            const auto properties = root.is_object() ? root.find("properties") : root.end();
            if (properties == root.end() || !properties->is_array()) {
                continue;
            }
            for (const json& property : *properties) {
                if (!property.is_object() || property.value("type", std::string()) != "Texture2D") {
                    continue;
                }
                const auto texture = property.find("default");
                if (texture != property.end() && texture->is_string()) {
                    mark(texture->get<std::string>(), property.value("linear", false));
                }
            }
        }
    }

    AssetReferences::TextureUsage AssetReferences::ResolveColorSpaces(const std::filesystem::path& source,
        const TextureUsage& requested)
    {
        const std::string setting = AssetDatabase::GetInstance().GetImportColorSpace(Logger::GetInstance().PathToUtf8(source));
        TextureUsage result;
        if (requested.srgb || (!requested.linear && !requested.normal)) {
            result.Mark(ApplyImportColorSpace(setting, TextureColorSpace::SRGB));
        }
        if (requested.linear) {
            result.Mark(ApplyImportColorSpace(setting, TextureColorSpace::Linear));
        }
        if (requested.normal) {
            result.Mark(ApplyImportColorSpace(setting, TextureColorSpace::Normal));
        }
        return result;
    }
}

#endif // CORE_EDITOR
