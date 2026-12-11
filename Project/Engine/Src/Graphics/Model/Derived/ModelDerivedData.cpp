#include "pch.h"
#include "ModelDerivedData.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Graphics/Model/Import/CmeshFile.h"
#include "Graphics/Model/Import/MeshImporter.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/CookedPath.h"
#include "Utility/Path/ProjectPaths.h"

namespace CoreEngine
{
    namespace
    {
        constexpr const char* kExtension = ".cmesh";

        /// @brief モデルの LOD の作り方（取り込み設定が無ければ自動）
        MeshLodMode LodModeOf(const std::filesystem::path& source)
        {
            return MeshImporter::ParseLodMode(
                AssetDatabase::GetInstance().GetImportLod(Logger::GetInstance().PathToUtf8(source)));
        }

        DerivedData::Request MakeRequest(const std::filesystem::path& source)
        {
            DerivedData::Request request;
            request.kind = ModelDerivedData::kKind;
            request.source = source;
            request.intermediate = DerivedData::IntermediatePath(ModelDerivedData::kKind, source, kExtension);
            request.settings = MeshImporter::Settings(LodModeOf(source));
            request.importerVersion = MeshImporter::kVersion;
            return request;
        }

        bool Import(const std::filesystem::path& source, const std::filesystem::path& output)
        {
            return MeshImporter::Import(source, output, LodModeOf(source));
        }

        /// @brief 探す頼み（クック済みの置き場も入れる）
        DerivedData::Request MakeFindRequest(const std::filesystem::path& source)
        {
            DerivedData::Request request = MakeRequest(source);
            if (const std::filesystem::path relative = ProjectPaths::MakeRelative(source); !relative.empty()) {
                request.cooked = CookedPath::Resolve(ModelDerivedData::ToCookedPath(relative));
            }
            return request;
        }
    }

    std::filesystem::path ModelDerivedData::ToCookedPath(const std::filesystem::path& sourceRelative)
    {
        std::filesystem::path cooked = CookedPath::FromSource(sourceRelative);
        if (!cooked.empty()) {
            cooked += kExtension;
        }
        return cooked;
    }

    std::filesystem::path ModelDerivedData::ToSourcePath(const std::filesystem::path& cookedRelative)
    {
        std::filesystem::path source = CookedPath::ToSource(cookedRelative);
        const std::wstring name = source.filename().wstring();
        const std::wstring extension = std::filesystem::path(kExtension).wstring();
        if (source.empty() || name.size() <= extension.size() || !name.ends_with(extension)) {
            return {};
        }
        source.replace_filename(name.substr(0, name.size() - extension.size()));
        return source;
    }

    std::string ModelDerivedData::Settings(const std::filesystem::path& source)
    {
        return MeshImporter::Settings(LodModeOf(source));
    }

    DerivedData::Result ModelDerivedData::Find(const std::filesystem::path& source)
    {
        return DerivedData::Find(MakeFindRequest(source), Import);
    }

    DerivedData::Result ModelDerivedData::EnsureIntermediate(const std::filesystem::path& source)
    {
        return DerivedData::EnsureIntermediate(MakeRequest(source), Import);
    }

    bool ModelDerivedData::Load(const std::filesystem::path& source, MeshAsset& asset)
    {
        DerivedData::Result derived = Find(source);
        if (derived.path.empty()) {
            return false;
        }
        if (CmeshFile::Read(derived.path, asset)) {
            return true;
        }

        // 開発中の置き場の物が読めなければ、消して作り直す
        Logger& log = Logger::GetInstance();
        if (derived.origin != DerivedData::Origin::Cooked && !CookedPath::IsCookedBuild()) {
            std::error_code ec;
            std::filesystem::remove(derived.path, ec);
            derived = EnsureIntermediate(source);
            if (!derived.path.empty() && CmeshFile::Read(derived.path, asset)) {
                return true;
            }
        }
        log.Logf(LogLevel::Error, LogCategory::Resource, "モデルの .cmesh を読めません: {}", log.PathToUtf8(derived.path));
        return false;
    }

    bool ModelDerivedData::LoadExisting(const std::filesystem::path& source, MeshAsset& asset)
    {
        return DerivedData::ReadExisting(MakeFindRequest(source), true,
            [&asset](const std::filesystem::path& derived) { return CmeshFile::Read(derived, asset); });
    }
}
