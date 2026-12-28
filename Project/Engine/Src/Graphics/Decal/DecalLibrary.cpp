#include "pch.h"
#include "DecalLibrary.h"

#include "Graphics/Asset/AssetInfo.h"
#include "Graphics/Texture/TextureManager.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#include <algorithm>
#include <system_error>

namespace CoreEngine
{
    namespace
    {
        constexpr uint32_t kCheckIntervalFrames = 30; ///< ファイルの更新を見る間隔 [フレーム]

        std::filesystem::file_time_type WriteTimeOf(const std::filesystem::path& path)
        {
            std::error_code error;
            const auto time = std::filesystem::last_write_time(path, error);
            return error ? std::filesystem::file_time_type{} : time;
        }

        void ApplyDocument(DecalLook& look, const DecalDocument& document)
        {
            look.document = document;
            look.halfTexel = 0.0f;
            const auto load = [&](const AssetRef<TextureAsset>& texture, TextureColorSpace colorSpace) {
                const std::string path = texture.GetPath();
                if (path.empty()) {
                    return D3D12_GPU_DESCRIPTOR_HANDLE{};
                }
                const TextureManager::LoadedTexture loaded = TextureManager::GetInstance().Load(path, colorSpace);
                if (loaded.texture) {
                    const D3D12_RESOURCE_DESC desc = loaded.texture->GetDesc();
                    const float shortSide = static_cast<float>((std::min)(desc.Width, static_cast<UINT64>(desc.Height)));
                    look.halfTexel = (std::max)(look.halfTexel, 0.5f / shortSide);
                }
                return loaded.gpuHandle;
            };
            look.colorTexture = load(document.colorTexture, TextureColorSpace::SRGB);
            look.opacityTexture = load(document.opacityTexture, TextureColorSpace::Linear);
            look.normalTexture = load(document.normalTexture, TextureColorSpace::Normal);
            look.surfaceTexture = load(document.surfaceTexture, TextureColorSpace::Linear);
            look.emissiveTexture = load(document.emissiveTexture, TextureColorSpace::SRGB);
        }
    }

    DecalLibrary& DecalLibrary::GetInstance()
    {
        static DecalLibrary instance;
        return instance;
    }

    std::shared_ptr<const DecalLook> DecalLibrary::Get(std::string_view pathOrName)
    {
        if (pathOrName.empty()) {
            return nullptr;
        }
        const AssetInfo* const info = FindAssetInfo(pathOrName, AssetType::Decal);
        if (!info) {
            Logger::GetInstance().Warnf(LogCategory::Graphics, "デカールが見つかりません: {}", pathOrName);
            return nullptr;
        }
        const std::string path = ToAssetPath(*info);
        if (const auto it = entries_.find(path); it != entries_.end()) {
            return it->second.look;
        }

        Entry entry;
        entry.fullPath = ProjectPaths::Resolve(path);
        entry.writeTime = WriteTimeOf(entry.fullPath);
        DecalDocument document;
        if (!DecalDocument::LoadFile(path, document)) {
            Logger::GetInstance().Warnf(LogCategory::Graphics, "デカールを読めません: {}", path);
            return nullptr;
        }
        entry.look = std::make_shared<DecalLook>();
        ApplyDocument(*entry.look, document);
        return entries_.emplace(path, std::move(entry)).first->second.look;
    }

    void DecalLibrary::Update(const std::filesystem::path& fullPath, const DecalDocument& document)
    {
        std::error_code error;
        for (auto& [path, entry] : entries_) {
            if (std::filesystem::equivalent(entry.fullPath, fullPath, error)) {
                ApplyDocument(*entry.look, document);
                entry.writeTime = WriteTimeOf(entry.fullPath);
            }
        }
    }

    void DecalLibrary::CheckFileChanges()
    {
        if (framesUntilCheck_ > 0) {
            --framesUntilCheck_;
            return;
        }
        framesUntilCheck_ = kCheckIntervalFrames;
        for (auto& [path, entry] : entries_) {
            const auto time = WriteTimeOf(entry.fullPath);
            if (time == entry.writeTime) {
                continue;
            }
            entry.writeTime = time;
            DecalDocument document;
            if (DecalDocument::LoadFile(path, document)) {
                ApplyDocument(*entry.look, document);
            }
        }
    }
}
