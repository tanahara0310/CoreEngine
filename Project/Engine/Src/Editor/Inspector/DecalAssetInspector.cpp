#include "pch.h"
#include "DecalAssetInspector.h"

#ifdef CORE_EDITOR

#include "Editor/Command/EditorCommandStack.h"
#include "Editor/Decal/DecalPlaceTool.h"
#include "Editor/ImGui/ImGuiAll.h"
#include "Editor/Inspector/InspectorLayout.h"
#include "Editor/Inspector/InspectorRenderer.h"
#include "Editor/Project/AssetFileOperations.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Graphics/Asset/AssetInfo.h"
#include "Graphics/Asset/AssetRef.h"
#include "Graphics/Decal/DecalDocument.h"
#include "Graphics/Decal/DecalLibrary.h"
#include "Utility/Logger/Logger.h"

#include <initializer_list>
#include <system_error>

namespace CoreEngine::Editor::DecalAssetInspector
{
    namespace
    {
        constexpr const char* kExtension = ".decal";

        /// @brief 開いている .decal の中身
        struct Editing {
            std::filesystem::path file;
            std::filesystem::file_time_type writeTime{}; ///< 読んだか書いたときの更新時刻
            DecalDocument document;
            bool isLoaded = false;
            bool isDirty = false; ///< まだファイルへ書いていない変更があるか
        };
        Editing sEditing;

        std::filesystem::file_time_type WriteTimeOf(const std::filesystem::path& path)
        {
            std::error_code error;
            const auto time = std::filesystem::last_write_time(path, error);
            return error ? std::filesystem::file_time_type{} : time;
        }

        void SaveEditing()
        {
            if (!sEditing.isDirty) {
                return;
            }
            sEditing.isDirty = false;
            if (sEditing.document.SaveFile(Logger::GetInstance().PathToUtf8(sEditing.file))) {
                sEditing.writeTime = WriteTimeOf(sEditing.file);
                DecalLibrary::GetInstance().Update(sEditing.file, sEditing.document);
            }
        }

        /// @brief 選んだファイルを読む（選び直したときと、ほかで書き換わったときだけ）
        void OpenEditing(const std::filesystem::path& file)
        {
            if (sEditing.file == file && (sEditing.isDirty || sEditing.writeTime == WriteTimeOf(file))) {
                return;
            }
            SaveEditing();
            EditorCommandStack::Get().RemoveCommandsReferencing(&sEditing.document);
            sEditing.file = file;
            sEditing.writeTime = WriteTimeOf(file);
            sEditing.isLoaded = DecalDocument::LoadFile(Logger::GetInstance().PathToUtf8(file), sEditing.document);
        }
    }

    bool DrawFile(const std::filesystem::path& file)
    {
        if (file.extension() != kExtension) {
            SaveEditing();
            return false;
        }
        OpenEditing(file);
        UI::Separator();
        if (!sEditing.isLoaded) {
            InspectorLayout::Hint("デカールとして読めないファイルです。");
            return true;
        }

        if (const AssetInfo* const info =
                FindAssetInfo(Logger::GetInstance().PathToUtf8(file.filename()), AssetType::Decal)) {
            DecalPlaceTool::DrawSettings(ToAssetPath(*info));
        }

        static const json defaults = DecalDocument{}.ToJson();
        InspectorRenderer::DrawContext context;
        context.label = "デカール";
        context.owner = &sEditing.document;
        context.defaultParameters = &defaults;
        context.onChanged = [](const Reflection::PropertyDescriptor&) {
            sEditing.document.Clamp();
            sEditing.isDirty = true;
            DecalLibrary::GetInstance().Update(sEditing.file, sEditing.document);
        };
        const Reflection::TypeDescriptor& type = Reflection::TypeDescriptorHolder<DecalDocument>::Get();
        const auto section = [&](const char* label, std::initializer_list<const char*> names) {
            UI::SectionHeader(label);
            InspectorRenderer::DrawProperties(type, &sEditing.document, context, names);
        };
        section("色", { "colorTexture", "opacityTexture", "color", "colorStrength" });
        section("凹凸", { "normalTexture", "normalScale", "normalStrength", "keepNormal" });
        section("質感", { "surfaceTexture", "surfaceMap", "roughness", "roughnessStrength", "metallic",
            "metallicStrength", "occlusionStrength" });
        section("発光", { "emissiveTexture", "emissiveColor", "emissiveStrength" });
        section("貼り方", { "fadeStartDegrees", "fadeEndDegrees", "columns", "rows", "placeSize" });

        if (!ImGui::IsAnyItemActive()) {
            SaveEditing();
        }
        return true;
    }

    bool Create(const std::filesystem::path& folder, const std::string& name,
        std::filesystem::path* created, std::string* error)
    {
        const auto fail = [error](const char* message) {
            if (error) {
                *error = message;
            }
            return false;
        };
        if (!AssetFileOperations::IsValidName(name, error)) {
            return false;
        }
        const std::filesystem::path file = folder / Logger::GetInstance().Utf8ToPath(name + kExtension);
        std::error_code ec;
        if (std::filesystem::exists(file, ec)) {
            return fail("同じ名前のファイルがあります。");
        }
        if (!DecalDocument{}.SaveFile(Logger::GetInstance().PathToUtf8(file))) {
            return fail("ファイルを書けません。");
        }
        AssetDatabase::GetInstance().ImportAsset(file);
        if (created) {
            *created = file;
        }
        return true;
    }
}

#endif // CORE_EDITOR
