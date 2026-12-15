#include "pch.h"
#include "VfxEditorDocument.h"

#ifdef CORE_EDITOR

#include "Graphics/Asset/AssetDatabase.h"
#include "Graphics/Asset/AssetRef.h"
#include "Particle/Emitter/CpuEmitter.h"
#include "Particle/Emitter/GpuEmitter.h"
#include "Utility/JsonManager/JsonManager.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#include <algorithm>
#include <fstream>
#include <system_error>

namespace CoreEngine::Editor
{
    namespace
    {
        /// @brief 新しい放出元に貼る画像
        constexpr const char* kDefaultParticleTexture = "Engine/Assets/Textures/Particle/Default.png";
    }

    std::unique_ptr<VfxEditorDocument> VfxEditorDocument::Load(const std::filesystem::path& sourceFile)
    {
        Logger& log = Logger::GetInstance();
        const json root = JsonManager::ParseTextFile(sourceFile);
        VisualEffectDocument loaded;
        if (root.is_discarded() || !VisualEffectDocument::FromJson(root, loaded)) {
            log.Warnf(LogCategory::Resource, "エフェクトを開けません: {}", log.PathToUtf8(sourceFile));
            return nullptr;
        }

        auto document = std::make_unique<VfxEditorDocument>();
        document->file = sourceFile;
        document->assetPath = ToAssetPath(sourceFile);
        document->title = log.PathToUtf8(sourceFile.stem());
        document->data = std::move(loaded);
        document->currentText = ToText(document->data);
        document->savedText = document->currentText;
        document->committedText = document->currentText;
        document->selectedEmitter = document->data.emitters.empty() ? -1 : 0;
        document->selectOnNextFrame = true;
        return document;
    }

    std::string VfxEditorDocument::ToText(const VisualEffectDocument& effect)
    {
        return JsonManager::ToFileText(effect.ToJson());
    }

    bool VfxEditorDocument::WriteText(const std::filesystem::path& target, const std::string& text)
    {
        std::error_code ec;
        std::filesystem::create_directories(target.parent_path(), ec);
        std::filesystem::path temporary = target;
        temporary += L".tmp";
        {
            std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
            out << text;
            out.close();
            if (!out) {
                std::filesystem::remove(temporary, ec);
                return false;
            }
        }
        std::filesystem::rename(temporary, target, ec);
        if (ec) {
            std::filesystem::remove(temporary, ec);
            return false;
        }
        return true;
    }

    std::string VfxEditorDocument::ToAssetPath(const std::filesystem::path& fullPath)
    {
        const std::filesystem::path relative = ProjectPaths::MakeRelative(fullPath);
        std::string text = Logger::GetInstance().PathToUtf8(relative.empty() ? fullPath : relative);
        std::replace(text.begin(), text.end(), '\\', '/');
        return text;
    }

    json VfxEditorDocument::CaptureModules(const EmitterBase& emitter)
    {
        json modules = json::object();
        emitter.SaveModulesToJson(modules);
        // ブレンドとビルボードの値は外す（放出元の描き方の欄で持つ）
        modules.erase("blendMode");
        modules.erase("billboardType");
        return modules;
    }

    VisualEffectEmitterDesc VfxEditorDocument::MakeDefaultEmitter(const std::string& name, ParticleBackend backend,
        float cycle)
    {
        VisualEffectEmitterDesc desc;
        desc.name = name;
        desc.backend = backend;
        if (backend == ParticleBackend::GPU) {
            const GpuEmitter defaults;
            desc.modules = CaptureModules(defaults);
        } else {
            const CpuEmitter defaults;
            desc.modules = CaptureModules(defaults);
        }
        if (desc.modules.contains("main") && desc.modules["main"].is_object()) {
            desc.modules["main"]["duration"] = (std::max)(cycle, 0.05f);
        }
        desc.texture.path = kDefaultParticleTexture;
        if (const AssetInfo* const info = FindAssetInfo(kDefaultParticleTexture, AssetType::Texture)) {
            desc.texture.guid = info->guid;
        }
        return desc;
    }

    VisualEffectDocument VfxEditorDocument::MakeEmpty()
    {
        VisualEffectDocument effect;
        effect.duration = 2.0f;
        effect.loop = true;
        effect.emitters.push_back(MakeDefaultEmitter("放出元 1", ParticleBackend::CPU, effect.duration));
        return effect;
    }

    bool VfxEditorDocument::Restore(const std::string& text)
    {
        const json root = json::parse(text, nullptr, false);
        VisualEffectDocument restored;
        if (root.is_discarded() || !VisualEffectDocument::FromJson(root, restored)) {
            return false;
        }
        data = std::move(restored);
        currentText = ToText(data);
        committedText = currentText;
        pendingLabel.clear();
        drag = VfxTimelineDrag::None;
        dragEmitter = -1;
        if (selectedEmitter >= static_cast<int>(data.emitters.size())) {
            selectedEmitter = data.emitters.empty() ? -1 : static_cast<int>(data.emitters.size()) - 1;
        }
        return true;
    }

    bool VfxEditorDocument::Save()
    {
        Logger& log = Logger::GetInstance();
        const std::string text = ToText(data);
        if (!WriteText(file, text)) {
            notice = "保存できません（ファイルを書けません）。";
            log.Warnf(LogCategory::Resource, "エフェクト「{}」: {}", title, notice);
            return false;
        }
        currentText = text;
        savedText = text;
        AssetDatabase::GetInstance().ImportAsset(file);
        notice = "保存しました。";
        log.Infof(LogCategory::Resource, "エフェクト「{}」を保存しました", title);
        return true;
    }

    void VfxEditorDocument::MarkChanged(const char* label)
    {
        if (pendingLabel.empty()) {
            pendingLabel = label;
        }
    }

    VisualEffectEmitterDesc* VfxEditorDocument::SelectedEmitter()
    {
        if (selectedEmitter < 0 || selectedEmitter >= static_cast<int>(data.emitters.size())) {
            return nullptr;
        }
        return &data.emitters[static_cast<size_t>(selectedEmitter)];
    }

    VisualEffectTrackEvent* VfxEditorDocument::SelectedTrackEvent()
    {
        if (selectedTrack < 0 || selectedTrack >= static_cast<int>(data.track.size())) {
            return nullptr;
        }
        return &data.track[static_cast<size_t>(selectedTrack)];
    }

    std::string VfxEditorDocument::UniqueEmitterName(const std::string& base) const
    {
        const auto taken = [this](const std::string& name) {
            return std::any_of(data.emitters.begin(), data.emitters.end(),
                [&name](const VisualEffectEmitterDesc& desc) { return desc.name == name; });
            };
        if (!taken(base)) {
            return base;
        }
        for (int number = 2;; ++number) {
            std::string candidate = base + " " + std::to_string(number);
            if (!taken(candidate)) {
                return candidate;
            }
        }
    }
}

#endif // CORE_EDITOR
