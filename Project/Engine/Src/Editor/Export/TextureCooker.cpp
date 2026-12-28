#include "pch.h"
#include "Editor/Export/TextureCooker.h"

#ifdef CORE_EDITOR

#include "Editor/Project/AssetReferences.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Graphics/Texture/Cook/CookedTexture.h"
#include "Graphics/Texture/Derived/TextureDerivedData.h"
#include "Utility/Compression/CompressedFile.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#include <format>
#include <fstream>
#include <unordered_map>

namespace CoreEngine::Editor
{
    namespace
    {
        /// @brief Windows で扱えるパスの長さの上限（終端の文字を除く）
        constexpr size_t kMaxPathLength = 259;

        /// @brief path を UTF-8 にする
        std::string ToUtf8(const std::filesystem::path& path)
        {
            return Logger::GetInstance().PathToUtf8(path);
        }
    }

    std::vector<CookTarget> TextureCooker::PlanTargets(const std::vector<std::filesystem::path>& sources)
    {
        // モデルの .cmesh のマテリアルと、.mat や .decal などのアセットから、画像ごとに頼まれる色空間を集める
        std::vector<AssetReferences::ReachedAsset> models;
        for (const AssetInfo* model : AssetDatabase::GetInstance().GetAssetsOfType(AssetType::Model)) {
            models.push_back({ model->fullPath, model->type });
        }
        AssetReferences::TextureUsageMap usages;
        AssetReferences::AddModelUsages(
            AssetReferences::LoadModelTextures(models, nullptr, AssetReferences::ModelLoad::ImportIfNeeded), usages);
        AssetReferences::AddMaterialUsages(usages);

        std::vector<CookTarget> targets;
        targets.reserve(sources.size());
        for (const std::filesystem::path& source : sources) {
            CookTarget target;
            target.source = source;
            target.relative = ProjectPaths::MakeRelative(source);
            if (target.relative.empty() || !CookedTexture::IsCookable(source)) {
                continue;
            }
            const auto found = usages.find(AssetReferences::MakeFileKey(source));
            const AssetReferences::TextureUsage usage = AssetReferences::ResolveColorSpaces(source,
                (found != usages.end()) ? found->second : AssetReferences::TextureUsage{});
            target.srgb = usage.srgb;
            target.linear = usage.linear;
            target.normal = usage.normal;
            targets.push_back(std::move(target));
        }
        return targets;
    }

    std::string TextureCooker::Cook(const CookTarget& target, const std::filesystem::path& destination,
        int& writtenFiles, std::uintmax_t& writtenBytes, std::vector<CookRecord>& records)
    {
        const std::string guid = AssetDatabase::GetInstance().GetGUID(target.source);

        for (const TextureColorSpace colorSpace : { TextureColorSpace::SRGB, TextureColorSpace::Linear, TextureColorSpace::Normal }) {
            if ((colorSpace == TextureColorSpace::SRGB && !target.srgb) ||
                (colorSpace == TextureColorSpace::Linear && !target.linear) ||
                (colorSpace == TextureColorSpace::Normal && !target.normal)) {
                continue;
            }

            const std::filesystem::path cookedRelative = CookedTexture::ToCookedPath(target.relative, colorSpace);
            const std::filesystem::path cooked = destination / cookedRelative;
            if (cooked.native().size() > kMaxPathLength) {
                return std::format("{} は {} 文字あり、Windows のパスの上限（{} 文字）を超えるので書けません。"
                    "プロジェクトをもっと短いパスの場所へ移してください",
                    ToUtf8(cooked), cooked.native().size(), kMaxPathLength);
            }
            std::error_code ec;
            std::filesystem::create_directories(cooked.parent_path(), ec);
            if (ec) {
                return ToUtf8(cooked.parent_path()) + " を作れませんでした";
            }

            // 開発中の派生データを新しくしてから、圧縮して写す
            const DerivedData::Result derived = TextureDerivedData::EnsureIntermediate(target.source, colorSpace);
            if (derived.path.empty()) {
                return ToUtf8(target.relative) + " を DDS に変換できませんでした";
            }
            if (!CompressedFile::WriteCompressed(derived.path, cooked)) {
                return ToUtf8(cooked) + " を書けませんでした";
            }

            const std::uintmax_t size = std::filesystem::file_size(cooked, ec);
            writtenBytes += ec ? 0 : size;
            ++writtenFiles;
            records.push_back({ ToUtf8(target.relative), guid, ToUtf8(cookedRelative),
                TextureDerivedData::Settings(target.source, colorSpace), derived.key });
        }
        return {};
    }

    std::string TextureCooker::MergeDuplicates(const std::filesystem::path& destination, std::vector<CookRecord>& records,
        int& removedFiles, std::uintmax_t& removedBytes)
    {
        // 派生キーごとに、綴りがいちばん前の DDS を残す（どのスレッドが先に終わっても同じ結果にする）
        std::unordered_map<std::string, std::string> kept;
        for (const CookRecord& record : records) {
            if (record.key.empty()) {
                continue;
            }
            auto [it, inserted] = kept.try_emplace(record.key, record.derived);
            if (!inserted && record.derived < it->second) {
                it->second = record.derived;
            }
        }

        Logger& log = Logger::GetInstance();
        std::string aliases;
        for (CookRecord& record : records) {
            const auto found = record.key.empty() ? kept.end() : kept.find(record.key);
            if (found == kept.end() || found->second == record.derived) {
                continue;
            }
            const std::filesystem::path duplicate = destination / log.Utf8ToPath(record.derived);
            std::error_code ec;
            const std::uintmax_t size = std::filesystem::file_size(duplicate, ec);
            if (!std::filesystem::remove(duplicate, ec) || ec) {
                return ToUtf8(duplicate) + " を消せませんでした";
            }
            ++removedFiles;
            removedBytes += size;
            aliases += std::format("{}\t{}\n", record.derived, found->second);
            record.derived = found->second;
        }
        if (aliases.empty()) {
            return {};
        }

        const std::filesystem::path aliasFile = destination / CookedTexture::kAliasFileName;
        std::ofstream file(aliasFile, std::ios::binary | std::ios::trunc);
        file.write(aliases.data(), static_cast<std::streamsize>(aliases.size()));
        return file ? std::string() : ToUtf8(aliasFile) + " を書けませんでした";
    }
}

#endif // CORE_EDITOR
