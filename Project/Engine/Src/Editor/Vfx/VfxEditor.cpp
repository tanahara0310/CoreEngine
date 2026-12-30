#include "pch.h"
#include "VfxEditor.h"

#ifdef CORE_EDITOR

#include "VfxEditorDocument.h"

#include "Editor/Command/EditorCommand.h"
#include "Editor/Command/EditorCommandStack.h"
#include "Editor/ImGui/EditorTheme.h"
#include "Editor/ImGui/ImGuiAll.h"
#include "Editor/ImGui/ParticleSystemDebugUI.h"
#include "Editor/ImGui/Widgets/CurveEditor.h"
#include "Editor/ImGui/Widgets/ParticleValueFields.h"
#include "Editor/Inspector/InspectorRenderer.h"
#include "Editor/Panel/EditorPanelRegistry.h"
#include "Editor/Scene/EditorSceneAccess.h"
#include "Editor/Scene/SceneDebugEditor.h"
#include "EngineSystem/EngineSystem.h"
#include "EngineSystem/PlaybackState.h"
#include "GameObject/GameObject.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Particle/Emitter/CpuEmitter.h"
#include "Particle/Emitter/GpuEmitter.h"
#include "Particle/ParticleBillboardNames.h"
#include "Particle/ParticleSystemComponentBase.h"
#include "Particle/Vfx/VisualEffectComponent.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/JsonManager/JsonManager.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <system_error>

namespace CoreEngine::Editor
{
    namespace
    {
        constexpr float kRepeatDelay = 0.5f;
        constexpr const char* kExtension = ".vfx";
        constexpr const char* kExportFolder = "Application/Assets/Effects";
        constexpr const char* kCloseDialog = "保存していない変更##VfxClose";

        // 時間軸
        constexpr float kRulerHeight = 22.0f;
        constexpr float kRowHeight = 26.0f;
        constexpr float kNameWidth = 110.0f;
        constexpr float kHandleWidth = 6.0f;

        /// @brief 時間軸の出来事の種類の名前（VisualEffectTrackType の並び）
        constexpr std::array<const char*, 3> kTrackTypeNames = { "音", "カメラの揺れ", "光" };

        /// @brief 時間軸の行に印と並べる短い名前
        constexpr std::array<const char*, 3> kTrackShortNames = { "音", "揺れ", "光" };

        /// @brief 時間軸の出来事の印の色
        ImVec4 TrackColor(VisualEffectTrackType type)
        {
            switch (type) {
            case VisualEffectTrackType::Shake: return ImVec4(0.74f, 0.56f, 1.0f, 1.0f);
            case VisualEffectTrackType::Light: return ImVec4(1.0f, 0.85f, 0.35f, 1.0f);
            default: return Theme::kAccentHover;
            }
        }

        /// @brief エフェクトの変更 1 回（前後の中身を JSON の文で持つ）
        class VfxEditCommand final : public IEditorCommand
        {
        public:
            VfxEditCommand(std::string label, const void* document, std::string before, std::string after)
                : label_(std::move(label)), document_(document), before_(std::move(before)), after_(std::move(after)) {}

            void Undo() override { VfxEditor::Get().RestoreDocument(document_, before_); }
            void Redo() override { VfxEditor::Get().RestoreDocument(document_, after_); }
            std::string GetLabel() const override { return label_; }
            bool References(const void* target) const override { return target != nullptr && target == document_; }
            bool AffectsScene() const override { return false; }
            bool SurvivesSceneReload() const override { return true; }

        private:
            std::string label_;
            const void* document_ = nullptr;
            std::string before_;
            std::string after_;
        };

        /// @brief 放出元の 1 周の長さ（主モジュールの持続時間）
        float EmitterCycle(const VisualEffectEmitterDesc& desc)
        {
            const auto main = desc.modules.find("main");
            const float duration = main != desc.modules.end() ? JsonManager::SafeGet(*main, "duration", 5.0f) : 5.0f;
            return (std::max)(duration, 0.01f);
        }

        /// @brief 放出元が周期を繰り返すか
        bool EmitterLooping(const VisualEffectEmitterDesc& desc)
        {
            const auto main = desc.modules.find("main");
            return main != desc.modules.end() ? JsonManager::SafeGet(*main, "looping", true) : true;
        }

        /// @brief 放出元の 1 周の長さを書き換える
        void SetEmitterCycle(VisualEffectEmitterDesc& desc, float duration)
        {
            if (!desc.modules.is_object()) {
                desc.modules = json::object();
            }
            json& main = desc.modules["main"];
            if (!main.is_object()) {
                main = json::object();
            }
            main["duration"] = duration;
        }

        /// @brief 時間軸に描く帯の終わり（繰り返す放出元はエフェクトの長さまで。1 周の端が先ならそこまで）
        float EmitterBarEnd(const VisualEffectEmitterDesc& desc, float effectDuration)
        {
            if (EmitterLooping(desc)) {
                return (std::max)(effectDuration, desc.start + EmitterCycle(desc));
            }
            return desc.start + EmitterCycle(desc);
        }

        /// @brief 時間軸の目盛りの間隔（秒）
        float RulerStep(float pixelsPerSecond)
        {
            constexpr std::array<float, 10> kSteps = { 0.05f, 0.1f, 0.25f, 0.5f, 1.0f, 2.0f, 5.0f, 10.0f, 30.0f, 60.0f };
            for (const float step : kSteps) {
                if (step * pixelsPerSecond >= 56.0f) {
                    return step;
                }
            }
            return kSteps.back();
        }

        /// @brief 0.01 秒に丸める
        float RoundTime(float seconds)
        {
            return std::round(seconds * 100.0f) / 100.0f;
        }

        /// @brief パスの名前に使えない文字を下線にする
        std::string SanitizeFileName(const std::string& name)
        {
            std::string result = name;
            for (char& c : result) {
                if (std::string_view("\\/:*?\"<>|").find(c) != std::string_view::npos) {
                    c = '_';
                }
            }
            const size_t first = result.find_first_not_of(" .");
            return first == std::string::npos ? std::string("Effect") : result.substr(first);
        }

        /// @brief エフェクトのアセットの絶対パス（引けなければ空）
        std::filesystem::path ResolveEffectFile(const Reflection::AssetRefValue& ref)
        {
            AssetDatabase& database = AssetDatabase::GetInstance();
            if (!ref.guid.empty()) {
                if (const AssetInfo* const info = database.FindAssetByGUID(ref.guid)) {
                    return info->fullPath;
                }
            }
            return ref.path.empty() ? std::filesystem::path() : ProjectPaths::Resolve(ref.path);
        }

        /// @brief 放出元の粒の数
        uint32_t AliveCountOf(const VisualEffectComponent& effect)
        {
            uint32_t total = 0;
            auto& mutableEffect = const_cast<VisualEffectComponent&>(effect);
            for (size_t index = 0; index < effect.GetEmitterCount(); ++index) {
                if (const EmitterBase* const emitter = mutableEffect.GetEmitter(index)) {
                    total += emitter->GetAliveCount();
                }
            }
            return total;
        }
    }

    VfxEditor::VfxEditor() = default;
    VfxEditor::~VfxEditor() = default;

    VfxEditor& VfxEditor::Get()
    {
        static VfxEditor instance;
        return instance;
    }

    void VfxEditor::Initialize(EngineSystem* engine)
    {
        engine_ = engine;
    }

    void VfxEditor::Finalize()
    {
        for (const std::unique_ptr<VfxEditorDocument>& document : documents_) {
            EditorCommandStack::Get().RemoveCommandsReferencing(document.get());
        }
        preview_.Forget();
        documents_.clear();
        activeDocument_ = 0;
        closingDocument_.reset();
        selectionObjects_ = nullptr;
        selectionTarget_ = ObjectId{};
        engine_ = nullptr;
    }

    VfxEditorDocument* VfxEditor::FindDocument(const void* document)
    {
        for (const std::unique_ptr<VfxEditorDocument>& candidate : documents_) {
            if (candidate.get() == document) {
                return candidate.get();
            }
        }
        return nullptr;
    }

    bool VfxEditor::Open(const std::filesystem::path& file)
    {
        for (const std::unique_ptr<VfxEditorDocument>& document : documents_) {
            std::error_code ec;
            if (document->file == file || std::filesystem::equivalent(document->file, file, ec)) {
                document->selectOnNextFrame = true;
                focusRequested_ = true;
                if (EditorPanel* const panel = EditorPanelRegistry::Get().Find(kPanelId)) {
                    panel->visible = true;
                }
                return true;
            }
        }

        std::unique_ptr<VfxEditorDocument> document = VfxEditorDocument::Load(file);
        if (!document) {
            return false;
        }
        documents_.push_back(std::move(document));

        focusRequested_ = true;
        if (EditorPanel* const panel = EditorPanelRegistry::Get().Find(kPanelId)) {
            panel->visible = true;
        }
        return true;
    }

    bool VfxEditor::HasUnsavedChanges() const
    {
        return std::any_of(documents_.begin(), documents_.end(),
            [](const std::unique_ptr<VfxEditorDocument>& document) { return document->IsDirty(); });
    }

    void VfxEditor::RestoreDocument(const void* target, const std::string& text)
    {
        if (VfxEditorDocument* const document = FindDocument(target)) {
            document->Restore(text);
        }
    }

    bool VfxEditor::CreateEffectFile(const std::filesystem::path& folder, const std::string& name,
        std::filesystem::path* created, std::string* error)
    {
        const auto fail = [error](const char* message) {
            if (error) {
                *error = message;
            }
            return false;
            };

        const size_t first = name.find_first_not_of(" \t");
        const size_t last = name.find_last_not_of(" \t");
        const std::string trimmed = first == std::string::npos ? std::string() : name.substr(first, last - first + 1);
        if (trimmed.empty()) {
            return fail("名前を入れてください。");
        }
        if (trimmed.find_first_of("\\/:*?\"<>|") != std::string::npos) {
            return fail("名前に使えない文字があります（\\ / : * ? \" < > |）。");
        }

        Logger& log = Logger::GetInstance();
        const std::filesystem::path directory = folder.is_absolute() ? folder : ProjectPaths::Resolve(log.PathToUtf8(folder));
        if (directory.empty()) {
            return fail("置くフォルダがありません。");
        }
        const std::filesystem::path file = directory / log.Utf8ToPath(trimmed + kExtension);
        std::error_code ec;
        if (std::filesystem::exists(file, ec)) {
            return fail("同じ名前のファイルがあります。");
        }
        if (!VfxEditorDocument::WriteText(file, VfxEditorDocument::ToText(VfxEditorDocument::MakeEmpty()))) {
            return fail("ファイルを書けません。");
        }
        AssetDatabase::GetInstance().ImportAsset(file);
        if (created) {
            *created = file;
        }
        if (error) {
            error->clear();
        }
        return true;
    }

    bool VfxEditor::ExportParticle(IComponent& particle)
    {
        auto* const system = dynamic_cast<ParticleSystemComponentBase*>(&particle);
        if (!system) {
            return false;
        }
        Logger& log = Logger::GetInstance();
        const EmitterBase& emitter = system->GetEmitter();
        const GameObject* const owner = particle.GetOwner();
        const std::string baseName = SanitizeFileName(owner ? owner->GetName() : std::string("Effect"));

        VisualEffectDocument effect;
        const auto& main = const_cast<EmitterBase&>(emitter).GetMainModule().GetData();
        effect.duration = (std::max)(main.duration, 0.05f);
        effect.loop = main.looping;
        VisualEffectEmitterDesc desc;
        desc.name = owner ? owner->GetName() : std::string("放出元 1");
        CaptureEmitter(const_cast<EmitterBase&>(emitter), desc);
        desc.modules = VfxEditorDocument::CaptureModules(emitter);
        effect.emitters.push_back(std::move(desc));

        const std::filesystem::path directory = ProjectPaths::Resolve(kExportFolder);
        std::filesystem::path file = directory / log.Utf8ToPath(baseName + kExtension);
        std::error_code ec;
        for (int number = 1; std::filesystem::exists(file, ec); ++number) {
            file = directory / log.Utf8ToPath(baseName + " (" + std::to_string(number) + ")" + kExtension);
        }
        if (!VfxEditorDocument::WriteText(file, VfxEditorDocument::ToText(effect))) {
            log.Warnf(LogCategory::Resource, "エフェクトとして書き出せません: {}", log.PathToUtf8(file));
            return false;
        }
        AssetDatabase::GetInstance().ImportAsset(file);
        log.Infof(LogCategory::Resource, "エフェクトとして書き出しました: {}", VfxEditorDocument::ToAssetPath(file));
        Open(file);
        return true;
    }

    // ---------------------------------------------------------------- 毎フレーム

    void VfxEditor::Tick()
    {
        if (!engine_) {
            return;
        }
        // 開いた窓を前へ出す（下段のほかのタブの裏にあれば、そのタブを選ぶ）
        if (focusRequested_ && ImGui::FindWindowByName(kPanelId)) {
            ImGui::SetWindowFocus(kPanelId);
            focusRequested_ = false;
        }
        // 窓を描かなかったフレーム（閉じた・ほかのタブの裏）はプレビューを消す
        const bool windowShown = drawnFrame_ >= ImGui::GetFrameCount() - 1;
        if (!windowShown || documents_.empty()) {
            preview_.Remove();
        }
        TickSelectionPreview(Time::UnscaledDeltaTime());
    }

    void VfxEditor::TickSelectionPreview(float deltaTime)
    {
        GameObjectManager* const objects = SceneAccess::Objects();
        const bool playMode = PlaybackStateManager::GetInstance().IsInPlayMode();
        SceneDebugEditor* const sceneEditor = SceneAccess::SceneEditor();
        GameObject* const selected = (!playMode && sceneEditor) ? sceneEditor->GetSelectedObject() : nullptr;
        VisualEffectComponent* const effect = selected ? selected->GetComponent<VisualEffectComponent>() : nullptr;
        const ObjectId target = effect ? selected->GetObjectId() : ObjectId{};

        if (target != selectionTarget_ || objects != selectionObjects_) {
            // 選びを外したら止めて粒を消す（再生を始めたときはゲームに任せる）
            if (!playMode && selectionTarget_.IsValid() && objects && objects == selectionObjects_) {
                if (GameObject* const previous = objects->FindObject(selectionTarget_)) {
                    if (VisualEffectComponent* const old = previous->GetComponent<VisualEffectComponent>()) {
                        old->Stop();
                        old->Clear();
                    }
                }
            }
            selectionTarget_ = target;
            selectionObjects_ = objects;
            selectionFinishedTime_ = 0.0f;
            if (effect) {
                effect->Restart();
            }
        }
        if (!effect) {
            return;
        }

        effect->Advance(deltaTime);
        if (effect->IsFinished()) {
            selectionFinishedTime_ += deltaTime;
            if (selectionFinishedTime_ >= kRepeatDelay) {
                effect->Restart();
                selectionFinishedTime_ = 0.0f;
            }
        } else {
            selectionFinishedTime_ = 0.0f;
        }
    }

    // ---------------------------------------------------------------- 窓

    void VfxEditor::Draw()
    {
        if (!engine_) {
            return;
        }
        drawnFrame_ = ImGui::GetFrameCount();
        if (documents_.empty()) {
            UI::Hint("Project で .vfx をダブルクリックすると、ここで開きます。");
            UI::Hint("新しいエフェクトは Project の右クリック > エフェクトを作成 で作れます。");
            UI::Hint("パーティクルの部品のインスペクタの「エフェクトとして書き出す」で、今の設定からも作れます。");
            return;
        }

        std::optional<size_t> closeNow;
        bool openCloseDialog = false;
        if (ImGui::BeginTabBar("##VfxTabs", ImGuiTabBarFlags_Reorderable)) {
            for (size_t index = 0; index < documents_.size(); ++index) {
                VfxEditorDocument& document = *documents_[index];
                const bool dirty = document.IsDirty();
                ImGuiTabItemFlags flags = dirty ? ImGuiTabItemFlags_UnsavedDocument : ImGuiTabItemFlags_None;
                if (document.selectOnNextFrame) {
                    flags |= ImGuiTabItemFlags_SetSelected;
                    document.selectOnNextFrame = false;
                }
                bool open = true;
                const std::string label = document.title + "###" + Logger::GetInstance().PathToUtf8(document.file);
                if (ImGui::BeginTabItem(label.c_str(), &open, flags)) {
                    activeDocument_ = index;
                    DrawDocument(document);
                    ImGui::EndTabItem();
                }
                if (!open) {
                    if (dirty) {
                        closingDocument_ = index;
                        openCloseDialog = true;
                    } else {
                        closeNow = index;
                    }
                }
            }
            ImGui::EndTabBar();
        }
        if (openCloseDialog) {
            ImGui::OpenPopup(kCloseDialog);
        }
        DrawCloseDialog();
        if (closeNow) {
            CloseDocument(*closeNow);
        }
    }

    void VfxEditor::DrawCloseDialog()
    {
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (!ImGui::BeginPopupModal(kCloseDialog, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            return;
        }
        VfxEditorDocument* const document = closingDocument_ && *closingDocument_ < documents_.size()
            ? documents_[*closingDocument_].get() : nullptr;
        if (!document) {
            closingDocument_.reset();
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        ImGui::Text("「%s」に保存していない変更があります。", document->title.c_str());
        ImGui::Spacing();
        std::optional<size_t> close;
        if (ImGui::Button("保存して閉じる")) {
            Save(*document);
            if (!document->IsDirty()) {
                close = closingDocument_;
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("保存せずに閉じる")) {
            close = closingDocument_;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("やめる")) {
            ImGui::CloseCurrentPopup();
            closingDocument_.reset();
        }
        ImGui::EndPopup();
        if (close) {
            closingDocument_.reset();
            CloseDocument(*close);
        }
    }

    void VfxEditor::CloseDocument(size_t index)
    {
        if (index >= documents_.size()) {
            return;
        }
        preview_.Remove();
        EditorCommandStack::Get().RemoveCommandsReferencing(documents_[index].get());
        documents_.erase(documents_.begin() + static_cast<std::ptrdiff_t>(index));
        if (activeDocument_ >= documents_.size()) {
            activeDocument_ = documents_.empty() ? 0 : documents_.size() - 1;
        }
    }

    void VfxEditor::Save(VfxEditorDocument& document)
    {
        if (document.Save()) {
            ReloadSceneEffects(document);
        }
    }

    void VfxEditor::ReloadSceneEffects(const VfxEditorDocument& document)
    {
        GameObjectManager* const objects = SceneAccess::Objects();
        if (!objects) {
            return;
        }
        const std::string guid = AssetDatabase::GetInstance().GetGUID(document.file);
        size_t reloaded = 0;
        for (const std::unique_ptr<GameObject>& object : objects->GetAllObjects()) {
            VisualEffectComponent* const effect = object ? object->GetComponent<VisualEffectComponent>() : nullptr;
            if (!effect) {
                continue;
            }
            const Reflection::AssetRefValue ref = effect->GetEffectRef();
            const bool same = (!guid.empty() && ref.guid == guid) || (!ref.path.empty() && ref.path == document.assetPath);
            if (same) {
                effect->ReloadEffect();
                ++reloaded;
            }
        }
        if (reloaded > 0) {
            Logger::GetInstance().Infof(LogCategory::Resource, "エフェクト「{}」を使う部品 {} 個を読み直しました",
                document.title, reloaded);
        }
    }

    void VfxEditor::DrawDocument(VfxEditorDocument& document)
    {
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S)) {
            Save(document);
        }

        const float deltaTime = document.previewPaused ? 0.0f : Time::UnscaledDeltaTime() * document.previewSpeed;
        preview_.Update(document, deltaTime);
        DrawToolbar(document);

        const ImGuiStyle& style = ImGui::GetStyle();
        const ImVec2 available = ImGui::GetContentRegionAvail();
        const float footer = document.notice.empty() ? 0.0f : ImGui::GetTextLineHeightWithSpacing() * 1.5f;
        const float height = (std::max)(160.0f, available.y - footer);
        const float leftWidth = std::clamp(available.x * 0.2f, 190.0f, 250.0f);
        const float rightWidth = std::clamp(available.x * 0.32f, 280.0f, 420.0f);
        const float timelineWidth = (std::max)(200.0f, available.x - leftWidth - rightWidth - style.ItemSpacing.x * 2.0f);

        ImGui::BeginChild("##VfxLeft", ImVec2(leftWidth, height), ImGuiChildFlags_Borders);
        DrawEmitterList(document);
        ImGui::EndChild();

        ImGui::SameLine();
        ImGui::BeginChild("##VfxTimeline", ImVec2(timelineWidth, height), ImGuiChildFlags_Borders,
            ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
        DrawTimeline(document);
        ImGui::EndChild();

        ImGui::SameLine();
        ImGui::BeginChild("##VfxInspector", ImVec2(0.0f, height), ImGuiChildFlags_Borders);
        if (document.SelectedTrackEvent()) {
            DrawTrackInspector(document);
        } else {
            DrawEmitterInspector(document);
        }
        ImGui::EndChild();

        if (!document.notice.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextDim);
            ImGui::TextWrapped("%s", document.notice.c_str());
            ImGui::PopStyleColor();
        }

        CommitIfChanged(document);
    }

    void VfxEditor::DrawToolbar(VfxEditorDocument& document)
    {
        if (ImGui::Button("保存")) {
            Save(document);
        }
        UI::Tooltip("Ctrl+S。保存すると、同じエフェクトを使うシーンの部品も読み直します。");
        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();

        VisualEffectComponent* const effect = preview_.Component();
        if (document.previewPaused) {
            if (ImGui::Button("再生")) {
                if (document.previewStopped) {
                    document.restartRequested = true;
                }
                document.previewPaused = false;
                document.previewStopped = false;
            }
        } else if (ImGui::Button("一時停止")) {
            document.previewPaused = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("止める")) {
            if (effect) {
                effect->Stop();
                effect->Clear();
            }
            document.previewPaused = true;
            document.previewStopped = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("初めから")) {
            document.restartRequested = true;
            document.previewPaused = false;
            document.previewStopped = false;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(130.0f);
        ImGui::SliderFloat("##speed", &document.previewSpeed, 0.1f, 2.0f, "速さ %.2f 倍");
        UI::Tooltip("プレビューの進み方（エフェクトには保存しない）");
        ImGui::SameLine();
        ImGui::Checkbox("繰り返し", &document.previewRepeat);
        UI::Tooltip("プレビューが終わったら頭から流し直す");
        ImGui::SameLine();
        static constexpr std::array<const char*, 3> kPlaceNames = { "カメラの前", "選んだ物", "原点" };
        int place = static_cast<int>(document.place);
        ImGui::SetNextItemWidth(120.0f);
        if (ImGui::Combo("##place", &place, kPlaceNames.data(), static_cast<int>(kPlaceNames.size()))) {
            document.place = static_cast<VfxPreviewPlace>(place);
            document.restartRequested = true;
        }
        UI::Tooltip("プレビューを出す場所（シーンのカメラの前 5m・Hierarchy で選んだ物・原点）");

        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();
        if (effect) {
            ImGui::Text("%.2f / %.2f 秒・粒 %u", effect->GetTime(), document.data.duration, AliveCountOf(*effect));
        } else {
            UI::Hint("シーンを開くとプレビューが出ます。");
        }
    }

    void VfxEditor::DrawEmitterList(VfxEditorDocument& document)
    {
        VisualEffectDocument& data = document.data;

        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 80.0f);
        if (ImGui::DragFloat("##duration", &data.duration, 0.01f, 0.05f, 600.0f, "長さ %.2f 秒")) {
            data.duration = (std::max)(data.duration, 0.05f);
            document.MarkChanged("長さ");
        }
        UI::Tooltip("エフェクトの長さ。ループしないなら、ここで放出を止める");
        ImGui::SameLine();
        if (ImGui::Checkbox("ループ", &data.loop)) {
            document.MarkChanged("ループ");
        }
        UI::Tooltip("長さまで来たら頭から繰り返す");

        UI::SectionHeader("放出元");
        const bool full = data.emitters.size() >= VisualEffectDocument::kMaxEmitters;
        ImGui::BeginDisabled(full);
        if (ImGui::Button("足す")) {
            ImGui::OpenPopup("##addEmitter");
        }
        ImGui::EndDisabled();
        if (full) {
            UI::Tooltip("1 つのエフェクトに持てる放出元は 16 本までです");
        }
        if (ImGui::BeginPopup("##addEmitter")) {
            const auto add = [&document](ParticleBackend backend) {
                const std::string name = document.UniqueEmitterName(backend == ParticleBackend::GPU ? "GPU の放出元" : "放出元");
                document.data.emitters.push_back(VfxEditorDocument::MakeDefaultEmitter(name, backend, document.data.duration));
                document.selectedEmitter = static_cast<int>(document.data.emitters.size()) - 1;
                document.selectedTrack = -1;
                document.MarkChanged("放出元を足す");
                };
            if (ImGui::MenuItem("CPU の放出元")) {
                add(ParticleBackend::CPU);
            }
            UI::Tooltip("少ない粒・細かい動き・モデルの粒・床との衝突");
            if (ImGui::MenuItem("GPU の放出元")) {
                add(ParticleBackend::GPU);
            }
            UI::Tooltip("数の多い単純な粒（雨・雪・火の粉）");
            ImGui::EndPopup();
        }

        VisualEffectEmitterDesc* const selected = document.SelectedEmitter();
        ImGui::SameLine();
        ImGui::BeginDisabled(!selected || full);
        if (ImGui::Button("写す") && selected) {
            VisualEffectEmitterDesc copy = *selected;
            copy.name = document.UniqueEmitterName(selected->name);
            const auto at = data.emitters.begin() + document.selectedEmitter + 1;
            data.emitters.insert(at, std::move(copy));
            ++document.selectedEmitter;
            document.MarkChanged("放出元を写す");
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!selected);
        if (ImGui::Button("消す") && selected) {
            data.emitters.erase(data.emitters.begin() + document.selectedEmitter);
            document.selectedEmitter = (std::min)(document.selectedEmitter, static_cast<int>(data.emitters.size()) - 1);
            document.MarkChanged("放出元を消す");
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        const int count = static_cast<int>(data.emitters.size());
        ImGui::BeginDisabled(!selected || document.selectedEmitter <= 0);
        if (ImGui::ArrowButton("##up", ImGuiDir_Up) && document.selectedEmitter > 0) {
            std::swap(data.emitters[document.selectedEmitter], data.emitters[document.selectedEmitter - 1]);
            --document.selectedEmitter;
            document.MarkChanged("放出元を並べ替える");
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!selected || document.selectedEmitter >= count - 1);
        if (ImGui::ArrowButton("##down", ImGuiDir_Down) && document.selectedEmitter < count - 1) {
            std::swap(data.emitters[document.selectedEmitter], data.emitters[document.selectedEmitter + 1]);
            ++document.selectedEmitter;
            document.MarkChanged("放出元を並べ替える");
        }
        ImGui::EndDisabled();
        UI::Tooltip("並びは描く順と時間軸の並び");

        UI::Spacing();
        for (int index = 0; index < static_cast<int>(data.emitters.size()); ++index) {
            VisualEffectEmitterDesc& desc = data.emitters[static_cast<size_t>(index)];
            ImGui::PushID(index);
            if (ImGui::Checkbox("##enabled", &desc.enabled)) {
                document.MarkChanged(desc.enabled ? "放出元を有効にする" : "放出元を無効にする");
            }
            UI::Tooltip("使うか（無効の放出元は再生しない）");
            ImGui::SameLine();
            const bool gpu = desc.backend == ParticleBackend::GPU;
            ImGui::PushStyleColor(ImGuiCol_Text, desc.enabled ? Theme::kText : Theme::kTextMute);
            if (ImGui::Selectable(desc.name.c_str(), document.selectedEmitter == index, ImGuiSelectableFlags_AllowOverlap,
                ImVec2(ImGui::GetContentRegionAvail().x - 40.0f, 0.0f))) {
                document.selectedEmitter = index;
                document.selectedTrack = -1;
            }
            ImGui::PopStyleColor();
            ImGui::SameLine();
            const bool eventOnly = !gpu && desc.eventOnly;
            ImGui::TextColored(gpu ? Theme::kWarm : Theme::kAccentHover, gpu ? "GPU" : (eventOnly ? "出来事" : "CPU"));
            if (eventOnly) {
                UI::Tooltip("CPU。ほかの放出元の出来事でだけ粒を出す");
            }
            ImGui::PopID();
        }
        if (data.emitters.empty()) {
            UI::Hint("「足す」で放出元を足してください。");
        }
    }

    void VfxEditor::DrawTimeline(VfxEditorDocument& document)
    {
        VisualEffectDocument& data = document.data;
        ImDrawList* const draw = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 available = ImGui::GetContentRegionAvail();
        const size_t emitterRows = (std::max)(data.emitters.size(), size_t{ 1 });
        const float trackTop = origin.y + kRulerHeight + kRowHeight * static_cast<float>(emitterRows);
        const float rowsHeight = kRowHeight * static_cast<float>(emitterRows + 1);
        const ImVec2 size(available.x, (std::max)(available.y, kRulerHeight + rowsHeight + 8.0f));

        const float left = origin.x + kNameWidth;
        const float right = origin.x + size.x - 12.0f;
        const float width = (std::max)(right - left, 40.0f);

        // 見える範囲（ドラッグの間は変えない）
        float span = data.duration;
        for (const VisualEffectEmitterDesc& desc : data.emitters) {
            span = (std::max)(span, EmitterBarEnd(desc, data.duration));
        }
        for (const VisualEffectTrackEvent& event : data.track) {
            span = (std::max)(span, event.time + (event.type == VisualEffectTrackType::Sound ? 0.0f : event.duration));
        }
        span = (std::max)(span * 1.15f, 0.5f);
        if (document.drag != VfxTimelineDrag::None && document.dragSpan > 0.0f) {
            span = document.dragSpan;
        }
        const float pixelsPerSecond = width / span;
        const auto toX = [&](float seconds) { return left + seconds * pixelsPerSecond; };

        // 目盛り
        const ImU32 textColor = ImGui::GetColorU32(Theme::kTextDim);
        const ImU32 lineColor = ImGui::GetColorU32(Theme::kOutline);
        const float step = RulerStep(pixelsPerSecond);
        for (float t = 0.0f; t <= span + 0.0001f; t += step) {
            const float x = toX(t);
            draw->AddLine(ImVec2(x, origin.y + kRulerHeight - 6.0f), ImVec2(x, origin.y + kRulerHeight + rowsHeight), lineColor);
            char label[32];
            std::snprintf(label, sizeof(label), step < 0.1f ? "%.2f" : (step < 1.0f ? "%.1f" : "%.0f"), t);
            draw->AddText(ImVec2(x + 3.0f, origin.y + 2.0f), textColor, label);
        }

        // エフェクトの長さ
        {
            const float x = toX(data.duration);
            const ImU32 color = ImGui::GetColorU32(Theme::kWarm);
            draw->AddLine(ImVec2(x, origin.y), ImVec2(x, origin.y + kRulerHeight + rowsHeight), color, 2.0f);
            draw->AddText(ImVec2(x + 4.0f, origin.y + kRulerHeight + rowsHeight + 2.0f), color,
                data.loop ? "長さ（ループ）" : "長さ");
        }

        // 放出元の帯
        const ImVec2 mouse = ImGui::GetMousePos();
        int hoveredRow = -1;
        VfxTimelineDrag hoveredPart = VfxTimelineDrag::None;
        for (int index = 0; index < static_cast<int>(data.emitters.size()); ++index) {
            const VisualEffectEmitterDesc& desc = data.emitters[static_cast<size_t>(index)];
            const float top = origin.y + kRulerHeight + kRowHeight * static_cast<float>(index);
            const float bottom = top + kRowHeight;
            if (document.selectedEmitter == index) {
                draw->AddRectFilled(ImVec2(origin.x, top), ImVec2(origin.x + size.x, bottom), ImGui::GetColorU32(Theme::kAccentMuted));
            }
            draw->PushClipRect(ImVec2(origin.x, top), ImVec2(left - 4.0f, bottom), true);
            draw->AddText(ImVec2(origin.x + 6.0f, top + (kRowHeight - ImGui::GetTextLineHeight()) * 0.5f),
                ImGui::GetColorU32(desc.enabled ? Theme::kText : Theme::kTextMute), desc.name.c_str());
            draw->PopClipRect();

            const bool gpu = desc.backend == ParticleBackend::GPU;
            ImVec4 barColor = gpu ? Theme::kWarm : Theme::kAccent;
            if (!desc.enabled) {
                barColor.w = 0.35f;
            }
            const float cycle = EmitterCycle(desc);
            const bool looping = EmitterLooping(desc);
            // エフェクトの長さまでを濃く、その先（流れない所）を薄く描く
            const float barEnd = EmitterBarEnd(desc, data.duration);
            const float solidEnd = (std::max)((std::min)(barEnd, data.duration), desc.start);
            const ImVec2 barMin(toX(desc.start), top + 5.0f);
            const ImVec2 barMax((std::max)(toX(solidEnd), barMin.x + 3.0f), bottom - 5.0f);
            draw->AddRectFilled(barMin, barMax, ImGui::GetColorU32(barColor), 3.0f);
            if (barEnd > solidEnd + 0.0001f) {
                ImVec4 faded = barColor;
                faded.w *= 0.3f;
                draw->AddRectFilled(ImVec2(barMax.x, barMin.y), ImVec2(toX(barEnd), barMax.y), ImGui::GetColorU32(faded), 3.0f);
            }

            // 周期の切れ目とバーストの印
            const ImU32 markColor = ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, desc.enabled ? 0.9f : 0.4f));
            const auto emission = desc.modules.find("emission");
            const json* const bursts = (emission != desc.modules.end() && emission->contains("bursts")) ? &(*emission)["bursts"] : nullptr;
            const int cycles = looping ? (std::min)(static_cast<int>(std::ceil((barEnd - desc.start) / cycle)), 200) : 1;
            for (int c = 0; c < cycles; ++c) {
                const float cycleStart = desc.start + cycle * static_cast<float>(c);
                if (cycleStart >= solidEnd) {
                    break;
                }
                if (c > 0) {
                    const float x = toX(cycleStart);
                    draw->AddLine(ImVec2(x, barMin.y), ImVec2(x, barMax.y), ImGui::GetColorU32(ImVec4(0.0f, 0.0f, 0.0f, 0.5f)), 1.0f);
                }
                if (!bursts || !bursts->is_array()) {
                    continue;
                }
                for (const json& burst : *bursts) {
                    const float time = JsonManager::SafeGet(burst, "time", 0.0f);
                    const int repeat = JsonManager::SafeGet(burst, "cycles", 1);
                    const float interval = (std::max)(JsonManager::SafeGet(burst, "interval", 0.1f), 0.01f);
                    const int shots = repeat <= 0 ? static_cast<int>(cycle / interval) + 1 : (std::min)(repeat, 64);
                    for (int s = 0; s < shots; ++s) {
                        const float t = (std::min)(time + interval * static_cast<float>(s), cycle);
                        const float at = cycleStart + t;
                        if (at > solidEnd + 0.0001f) {
                            break;
                        }
                        const float x = toX(at);
                        draw->AddTriangleFilled(ImVec2(x - 4.0f, barMin.y - 1.0f), ImVec2(x + 4.0f, barMin.y - 1.0f),
                            ImVec2(x, barMin.y + 6.0f), markColor);
                    }
                }
            }

            // 周期の端（ドラッグで長さを変える）
            const float handleX = toX(desc.start + cycle);
            draw->AddRectFilled(ImVec2(handleX - 2.0f, barMin.y), ImVec2(handleX + 2.0f, barMax.y), markColor, 1.0f);

            if (mouse.y >= top && mouse.y < bottom) {
                hoveredRow = index;
                if (std::fabs(mouse.x - handleX) <= kHandleWidth) {
                    hoveredPart = VfxTimelineDrag::End;
                } else if (mouse.x >= barMin.x && mouse.x <= (std::max)(barMax.x, toX(barEnd))) {
                    hoveredPart = VfxTimelineDrag::Body;
                }
            }
        }

        // 時間軸の出来事（音・揺れ・光）の行
        int hoveredTrack = -1;
        bool trackRowHovered = false;
        {
            const float top = trackTop;
            const float bottom = top + kRowHeight;
            const float midY = (top + bottom) * 0.5f;
            const float textY = top + (kRowHeight - ImGui::GetTextLineHeight()) * 0.5f;
            draw->AddLine(ImVec2(origin.x, top), ImVec2(origin.x + size.x, top), lineColor);
            draw->PushClipRect(ImVec2(origin.x, top), ImVec2(left - 4.0f, bottom), true);
            draw->AddText(ImVec2(origin.x + 6.0f, textY), ImGui::GetColorU32(Theme::kTextDim), "時間軸");
            draw->PopClipRect();
            if (data.track.empty()) {
                draw->AddText(ImVec2(left + 6.0f, textY), ImGui::GetColorU32(Theme::kTextMute), "右クリックで音・揺れ・光を足す");
            }
            for (int index = 0; index < static_cast<int>(data.track.size()); ++index) {
                const VisualEffectTrackEvent& event = data.track[static_cast<size_t>(index)];
                const ImVec4 color = TrackColor(event.type);
                const float x = toX(event.time);
                // 揺れと光は長さを薄い帯で描く
                if (event.type != VisualEffectTrackType::Sound) {
                    ImVec4 faded = color;
                    faded.w = 0.3f;
                    draw->AddRectFilled(ImVec2(x, midY - 3.0f), ImVec2((std::max)(toX(event.time + event.duration), x + 2.0f), midY + 3.0f),
                        ImGui::GetColorU32(faded), 2.0f);
                }
                const bool selected = document.selectedTrack == index;
                const float r = selected ? 7.0f : 6.0f;
                const ImVec2 a(x, midY - r);
                const ImVec2 b(x + r, midY);
                const ImVec2 c(x, midY + r);
                const ImVec2 d(x - r, midY);
                draw->AddQuadFilled(a, b, c, d, ImGui::GetColorU32(color));
                if (selected) {
                    draw->AddQuad(a, b, c, d, IM_COL32(255, 255, 255, 230), 1.5f);
                }
                draw->AddText(ImVec2(x + r + 3.0f, textY), ImGui::GetColorU32(color),
                    kTrackShortNames[static_cast<size_t>(event.type)]);
                if (mouse.y >= top && mouse.y < bottom && std::fabs(mouse.x - x) <= r + 2.0f) {
                    hoveredTrack = index;
                }
            }
            trackRowHovered = mouse.y >= top && mouse.y < bottom && mouse.x >= left;
        }

        // 再生の位置
        if (const VisualEffectComponent* const effect = preview_.Component()) {
            const float x = toX((std::min)(effect->GetTime(), span));
            const ImU32 color = ImGui::GetColorU32(Theme::kError);
            draw->AddLine(ImVec2(x, origin.y), ImVec2(x, origin.y + kRulerHeight + rowsHeight), color, 2.0f);
        }

        // 操作（帯をドラッグすると開始・端をドラッグすると 1 周の長さ）
        ImGui::InvisibleButton("##timeline", size);
        const bool hovered = ImGui::IsItemHovered();
        if (hovered && hoveredPart == VfxTimelineDrag::End) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        }
        if (ImGui::IsItemActivated() && hoveredTrack >= 0) {
            document.selectedTrack = hoveredTrack;
            document.selectedEmitter = -1;
            document.drag = VfxTimelineDrag::Track;
            document.dragTrack = hoveredTrack;
            document.dragMouseX = mouse.x;
            document.dragStartValue = data.track[static_cast<size_t>(hoveredTrack)].time;
            document.dragSpan = span;
        }
        if (ImGui::IsItemActivated() && hoveredRow >= 0) {
            document.selectedEmitter = hoveredRow;
            document.selectedTrack = -1;
            document.drag = hoveredPart;
            document.dragEmitter = hoveredRow;
            document.dragMouseX = mouse.x;
            const VisualEffectEmitterDesc& desc = data.emitters[static_cast<size_t>(hoveredRow)];
            document.dragStartValue = hoveredPart == VfxTimelineDrag::End ? EmitterCycle(desc) : desc.start;
            document.dragSpan = span;
        }
        if (ImGui::IsItemActive() && document.drag == VfxTimelineDrag::Track
            && document.dragTrack >= 0 && document.dragTrack < static_cast<int>(data.track.size())) {
            VisualEffectTrackEvent& event = data.track[static_cast<size_t>(document.dragTrack)];
            const float time = (std::max)(RoundTime(document.dragStartValue + (mouse.x - document.dragMouseX) / pixelsPerSecond), 0.0f);
            if (time != event.time) {
                event.time = time;
                document.MarkChanged("時間軸の出来事の時刻をずらす");
            }
            ImGui::SetTooltip("%.2f 秒", event.time);
        }
        if (ImGui::IsItemActive() && document.drag != VfxTimelineDrag::None && document.drag != VfxTimelineDrag::Track
            && document.dragEmitter >= 0 && document.dragEmitter < static_cast<int>(data.emitters.size())) {
            VisualEffectEmitterDesc& desc = data.emitters[static_cast<size_t>(document.dragEmitter)];
            const float delta = (mouse.x - document.dragMouseX) / pixelsPerSecond;
            if (document.drag == VfxTimelineDrag::Body) {
                const float start = (std::max)(RoundTime(document.dragStartValue + delta), 0.0f);
                if (start != desc.start) {
                    desc.start = start;
                    document.MarkChanged("開始をずらす");
                }
            } else {
                const float cycle = (std::max)(RoundTime(document.dragStartValue + delta), 0.05f);
                if (cycle != EmitterCycle(desc)) {
                    SetEmitterCycle(desc, cycle);
                    document.MarkChanged("放出元の長さを変える");
                }
            }
            ImGui::SetTooltip(document.drag == VfxTimelineDrag::Body ? "開始 %.2f 秒" : "1 周 %.2f 秒",
                document.drag == VfxTimelineDrag::Body ? desc.start : EmitterCycle(desc));
        }
        if (ImGui::IsItemDeactivated()) {
            document.drag = VfxTimelineDrag::None;
            document.dragEmitter = -1;
            document.dragTrack = -1;
            document.dragSpan = 0.0f;
        }
        if (hovered && document.drag == VfxTimelineDrag::None && hoveredPart != VfxTimelineDrag::None) {
            ImGui::SetTooltip(hoveredPart == VfxTimelineDrag::End
                ? "ドラッグで放出元の 1 周の長さを変える"
                : "ドラッグで開始をずらす（▼ はバースト）");
        } else if (hovered && document.drag == VfxTimelineDrag::None && trackRowHovered) {
            ImGui::SetTooltip(hoveredTrack >= 0
                ? "押すと右で直せる。ドラッグで時刻をずらす"
                : "右クリックで、この時刻に音・カメラの揺れ・光を足す");
        }

        // 右クリックで時間軸の出来事を足す
        if (hovered && trackRowHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            document.trackAddTime = (std::max)(RoundTime((mouse.x - left) / pixelsPerSecond), 0.0f);
            ImGui::OpenPopup("##addTrack");
        }
        if (ImGui::BeginPopup("##addTrack")) {
            const bool full = data.track.size() >= VisualEffectDocument::kMaxTrackEvents;
            for (size_t type = 0; type < kTrackTypeNames.size(); ++type) {
                char label[64];
                std::snprintf(label, sizeof(label), "%s を足す（%.2f 秒）", kTrackTypeNames[type], document.trackAddTime);
                if (ImGui::MenuItem(label, nullptr, false, !full)) {
                    VisualEffectTrackEvent event;
                    event.type = static_cast<VisualEffectTrackType>(type);
                    event.time = document.trackAddTime;
                    data.track.push_back(std::move(event));
                    document.selectedTrack = static_cast<int>(data.track.size()) - 1;
                    document.selectedEmitter = -1;
                    document.MarkChanged("時間軸の出来事を足す");
                }
            }
            if (full) {
                UI::Hint("時間軸の出来事は 32 個までです。");
            }
            ImGui::EndPopup();
        }
    }

    void VfxEditor::DrawTrackInspector(VfxEditorDocument& document)
    {
        VisualEffectTrackEvent* const event = document.SelectedTrackEvent();
        if (!event) {
            return;
        }

        UI::SectionHeader("時間軸の出来事");
        int type = static_cast<int>(event->type);
        if (ImGui::Combo("種類", &type, kTrackTypeNames.data(), static_cast<int>(kTrackTypeNames.size()))) {
            event->type = static_cast<VisualEffectTrackType>(type);
            document.MarkChanged("時間軸の出来事の種類を変える");
        }
        if (ImGui::DragFloat("時刻", &event->time, 0.01f, 0.0f, 600.0f, "%.2f 秒")) {
            event->time = (std::max)(event->time, 0.0f);
            document.MarkChanged("時間軸の出来事の時刻を変える");
        }
        UI::Tooltip("エフェクトの再生からこの秒数で起こす（ループでは周ごとに起こす）");
        UI::Spacing();

        switch (event->type) {
        case VisualEffectTrackType::Sound:
            ImGui::TextUnformatted("音");
            if (InspectorRenderer::DrawAssetRefPicker(AssetType::Audio, event->clip)) {
                document.MarkChanged("音を変える");
            }
            if (ImGui::SliderFloat("音量", &event->volume, 0.0f, 1.0f, "%.2f")) {
                document.MarkChanged("音量を変える");
            }
            if (ImGui::DragFloat("高さ", &event->pitch, 0.01f, 0.1f, 4.0f, "%.2f")) {
                event->pitch = std::clamp(event->pitch, 0.1f, 4.0f);
                document.MarkChanged("音の高さを変える");
            }
            UI::Tooltip("再生の速さの倍率（2 で 1 オクターブ上）");
            if (ImGui::DragFloat("弱め始める距離", &event->minDistance, 0.1f, 0.0f, 1000.0f, "%.1f m")) {
                event->minDistance = (std::max)(event->minDistance, 0.0f);
                event->maxDistance = (std::max)(event->maxDistance, event->minDistance);
                document.MarkChanged("音の距離を変える");
            }
            if (ImGui::DragFloat("聞こえる限界", &event->maxDistance, 0.5f, 0.0f, 10000.0f, "%.1f m")) {
                event->maxDistance = (std::max)(event->maxDistance, event->minDistance);
                document.MarkChanged("音の距離を変える");
            }
            UI::Hint("エフェクトの位置で 1 回鳴らす。聞き手（カメラの AudioListener）から遠いほど小さく、左右にも振る。");
            break;
        case VisualEffectTrackType::Shake:
            if (ImGui::DragFloat("強さ", &event->strength, 0.01f, 0.0f, 10.0f, "%.2f")) {
                event->strength = (std::max)(event->strength, 0.0f);
                document.MarkChanged("揺れの強さを変える");
            }
            UI::Tooltip("1 で爆発の既定の揺れ");
            if (ImGui::DragFloat("長さ", &event->duration, 0.01f, 0.01f, 10.0f, "%.2f 秒")) {
                event->duration = (std::max)(event->duration, 0.01f);
                document.MarkChanged("揺れの長さを変える");
            }
            if (ImGui::DragFloat("届く距離", &event->radius, 0.5f, 0.01f, 1000.0f, "%.1f m")) {
                event->radius = (std::max)(event->radius, 0.01f);
                document.MarkChanged("揺れの届く距離を変える");
            }
            UI::Hint("エフェクトの位置から揺らす。カメラが遠いほど弱く、届く距離で揺れない。再生中のゲームのカメラだけが揺れる。");
            break;
        case VisualEffectTrackType::Light:
            if (ImGui::ColorEdit3("色", &event->color.x, ImGuiColorEditFlags_Float)) {
                document.MarkChanged("光の色を変える");
            }
            if (ImGui::DragFloat("強さ", &event->intensity, 500.0f, 0.0f, 10000000.0f, "%.0f cd")) {
                event->intensity = (std::max)(event->intensity, 0.0f);
                document.MarkChanged("光の強さを変える");
            }
            UI::Tooltip("光度（ライトの点光源と同じ単位。点光源の既定は 100000）");
            if (ImGui::DragFloat("届く距離", &event->range, 0.1f, 0.01f, 1000.0f, "%.1f m")) {
                event->range = (std::max)(event->range, 0.01f);
                document.MarkChanged("光の届く距離を変える");
            }
            if (ImGui::DragFloat("長さ", &event->duration, 0.01f, 0.01f, 10.0f, "%.2f 秒")) {
                event->duration = (std::max)(event->duration, 0.01f);
                document.MarkChanged("光の長さを変える");
            }
            if (ImGui::DragFloat3("位置", &event->offset.x, 0.01f, -100.0f, 100.0f, "%.2f")) {
                document.MarkChanged("光の位置を変える");
            }
            UI::Tooltip("エフェクトの原点から見た位置");
            ImGui::TextUnformatted("強さの曲線");
            UI::Tooltip("横は長さの割合（0〜1）、縦は強さに掛ける倍率");
            {
                UI::Widgets::CurveEditorSpec spec;
                if (UI::Widgets::CurveEditor("##lightCurve", event->curve, nullptr, spec)) {
                    document.MarkChanged("光の強さの曲線を変える");
                }
            }
            UI::Hint("長さの間だけ点光源を灯す（影は落とさない）。点光源が 16 個あるときは灯さない。");
            break;
        }

        UI::Spacing();
        if (ImGui::Button("この出来事を消す")) {
            document.data.track.erase(document.data.track.begin() + document.selectedTrack);
            document.selectedTrack = -1;
            document.MarkChanged("時間軸の出来事を消す");
        }
    }

    void VfxEditor::DrawEmitterInspector(VfxEditorDocument& document)
    {
        VisualEffectEmitterDesc* const desc = document.SelectedEmitter();
        if (!desc) {
            UI::Hint("左の一覧で放出元を選ぶと、ここで直せます。");
            return;
        }
        const size_t descIndex = static_cast<size_t>(document.selectedEmitter);

        UI::SectionHeader("放出元");
        char name[128];
        std::snprintf(name, sizeof(name), "%s", desc->name.c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputText("##name", name, sizeof(name))) {
            const std::string next = name;
            if (!next.empty() && next != desc->name) {
                for (VisualEffectEmitterDesc& other : document.data.emitters) {
                    for (ParticleEventDesc& event : other.events) {
                        if (event.emitter == desc->name) {
                            event.emitter = next;
                        }
                    }
                }
                desc->name = next;
                document.MarkChanged("名前を変える");
            }
        }
        UI::Tooltip("名前（スクリプトの Emit(名前, 数) で指す）");

        static constexpr std::array<const char*, 2> kBackendNames = { "CPU", "GPU" };
        int backend = desc->backend == ParticleBackend::GPU ? 1 : 0;
        ImGui::SetNextItemWidth(120.0f);
        if (ImGui::Combo("計算する所", &backend, kBackendNames.data(), static_cast<int>(kBackendNames.size()))) {
            desc->backend = backend == 1 ? ParticleBackend::GPU : ParticleBackend::CPU;
            if (desc->backend == ParticleBackend::GPU) {
                desc->model = {};
                desc->draw.renderMode = ParticleRenderMode::Billboard;
            }
            document.MarkChanged("計算する所を変える");
        }
        UI::Tooltip("CPU：少ない粒・モデルの粒・床との衝突。GPU：数の多い単純な粒");

        ImGui::SetNextItemWidth(120.0f);
        if (ImGui::DragFloat("開始", &desc->start, 0.01f, 0.0f, 600.0f, "%.2f 秒")) {
            desc->start = (std::max)(desc->start, 0.0f);
            document.MarkChanged("開始を変える");
        }
        UI::Tooltip("エフェクトの再生から放出を始めるまで");
        if (ImGui::DragFloat3("位置", &desc->offsetPosition.x, 0.01f)) {
            document.MarkChanged("位置を変える");
        }
        UI::Tooltip("エフェクトの原点から見た位置");
        if (ImGui::DragFloat3("向き", &desc->offsetRotation.x, 0.5f, -360.0f, 360.0f, "%.1f°")) {
            document.MarkChanged("向きを変える");
        }
        UI::Tooltip("エフェクトの原点から見た向き（度）");

        UI::Spacing();
        UI::SectionHeader("描き方");
        ImGui::TextUnformatted("テクスチャ");
        if (InspectorRenderer::DrawAssetRefPicker(AssetType::Texture, desc->texture)) {
            document.MarkChanged("テクスチャを変える");
        }
        if (desc->backend == ParticleBackend::CPU) {
            ImGui::TextUnformatted("モデル");
            if (InspectorRenderer::DrawAssetRefPicker(AssetType::Model, desc->model)) {
                document.MarkChanged("モデルを変える");
            }
            UI::Tooltip("選ぶと、板ポリの代わりにモデルを粒として描く");
        }
        int blend = static_cast<int>(desc->blendMode);
        ImGui::SetNextItemWidth(160.0f);
        if (ImGui::Combo("ブレンド", &blend, kBlendModeNames, static_cast<int>(std::size(kBlendModeNames)))) {
            desc->blendMode = static_cast<BlendMode>(blend);
            document.MarkChanged("ブレンドを変える");
        }
        UI::Tooltip("アルファ：煙のように下を隠す。加算：火花のように光る");
        if (desc->model.path.empty() && desc->model.guid.empty()) {
            DrawBillboardSettings(document, *desc);
            DrawMaterialSettings(document, *desc);
        }

        if (desc->backend == ParticleBackend::CPU) {
            UI::Spacing();
            UI::SectionHeader("出来事");
            DrawEventSettings(document, *desc);
        }

        UI::Spacing();
        UI::SectionHeader("モジュール");
        EmitterBase* const live = preview_.FindEmitter(descIndex);
        if (!live) {
            UI::Hint(desc->enabled ? "プレビューを用意しています。" : "無効の放出元です。有効にするとモジュールを直せます。");
            return;
        }
        UI::HintF("粒 %u", live->GetAliveCount());
        if (ParticleSystemDebugUI::ShowEmitterModules(*live)) {
            desc->modules = VfxEditorDocument::CaptureModules(*live);
            if (VisualEffectComponent* const effect = preview_.Component()) {
                effect->MarkModulesApplied(descIndex, desc->modules);
            }
            document.MarkChanged("モジュールを変える");
        }
    }

    void VfxEditor::DrawReceiveLightSetting(VfxEditorDocument& document, ParticleDrawSettings& draw)
    {
        if (UI::Widgets::ToggleSwitch("光を受ける", &draw.receiveLight)) {
            document.MarkChanged("光を受けるを変える");
        }
        UI::Tooltip("シーンのライトと空の光で照らす。煙・ほこり・湯気に向く。切ると、粒の色のまま光って見える（火・火花・魔法）。"
            "点光源・スポット・エリアは影も付く。太陽の影は付かない。ブレンドが乗算の粒には効かない");
    }

    void VfxEditor::DrawBillboardSettings(VfxEditorDocument& document, VisualEffectEmitterDesc& desc)
    {
        ParticleDrawSettings& draw = desc.draw;
        if (desc.backend == ParticleBackend::CPU) {
            static constexpr std::array<const char*, 2> kRenderModeNames = { "粒ごとの板", "リボン（帯）" };
            int mode = static_cast<int>(draw.renderMode);
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::Combo("形", &mode, kRenderModeNames.data(), static_cast<int>(kRenderModeNames.size()))) {
                draw.renderMode = static_cast<ParticleRenderMode>(mode);
                document.MarkChanged("形を変える");
            }
            UI::Tooltip("リボン：生きている粒を生まれた順につないだ帯を描く。粒を止めて放出元を動かすと軌跡になる。帯の幅は粒の大きさ");
        }
        if (draw.renderMode == ParticleRenderMode::Ribbon && desc.backend == ParticleBackend::CPU) {
            static constexpr std::array<const char*, 2> kRibbonFacingNames = { "カメラへ向ける", "放出元の Y 軸" };
            int facing = static_cast<int>(draw.ribbon.facing);
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::Combo("幅の向き", &facing, kRibbonFacingNames.data(), static_cast<int>(kRibbonFacingNames.size()))) {
                draw.ribbon.facing = static_cast<ParticleRibbonFacing>(facing);
                document.MarkChanged("幅の向きを変える");
            }
            UI::Tooltip("カメラへ向ける：どこから見ても同じ幅の帯。放出元の Y 軸：粒が生まれたときの放出元の縦の向きに幅を取る。剣の刃の向きに合わせると、刃が通った面になる");
            static constexpr std::array<const char*, 2> kRibbonUVNames = { "帯に伸ばす", "長さで繰り返す" };
            int uv = static_cast<int>(draw.ribbon.uv);
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::Combo("UV の貼り方", &uv, kRibbonUVNames.data(), static_cast<int>(kRibbonUVNames.size()))) {
                draw.ribbon.uv = static_cast<ParticleRibbonUV>(uv);
                document.MarkChanged("UV の貼り方を変える");
            }
            UI::Tooltip("帯に伸ばす：帯の頭（新しい粒）から尻尾までにテクスチャ 1 枚。長さで繰り返す：決まった長さごとに 1 枚");
            if (draw.ribbon.uv == ParticleRibbonUV::Tile) {
                ImGui::SetNextItemWidth(160.0f);
                if (ImGui::DragFloat("繰り返す長さ", &draw.ribbon.tileLength, 0.01f, 0.01f, 100.0f, "%.2f m")) {
                    draw.ribbon.tileLength = (std::max)(draw.ribbon.tileLength, 0.01f);
                    document.MarkChanged("繰り返す長さを変える");
                }
            }
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::DragFloat("柔らかさ", &draw.softness, 0.01f, 0.0f, 20.0f, draw.softness > 0.0f ? "%.2f m" : "なし")) {
                draw.softness = (std::max)(draw.softness, 0.0f);
                document.MarkChanged("柔らかさを変える");
            }
            UI::Tooltip("後ろの物との距離がこの長さより近い所を薄くする");
            DrawReceiveLightSetting(document, draw);
            return;
        }

        int billboard = static_cast<int>(desc.billboard);
        ImGui::SetNextItemWidth(160.0f);
        if (ImGui::Combo("ビルボード", &billboard, kParticleBillboardNames, static_cast<int>(std::size(kParticleBillboardNames)))) {
            desc.billboard = static_cast<BillboardType>(billboard);
            document.MarkChanged("ビルボードを変える");
        }
        UI::Tooltip("速さの向き：火花や雨のように、動く向きに立てて速さに合わせて伸ばす");
        if (desc.billboard == BillboardType::VelocityAligned) {
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::DragFloat("伸ばす長さ", &draw.velocityStretch, 0.002f, 0.0f, 2.0f, "速さ × %.3f 秒")) {
                draw.velocityStretch = (std::max)(draw.velocityStretch, 0.0f);
                document.MarkChanged("伸ばす長さを変える");
            }
            UI::Tooltip("速さ（m/秒）にこの秒数を掛けた長さだけ、粒を縦に伸ばす");
        }

        ParticleFlipbook& flipbook = draw.flipbook;
        int cells[2] = { static_cast<int>(flipbook.columns), static_cast<int>(flipbook.rows) };
        const int maxCells = static_cast<int>(ParticleDrawSettings::kMaxFlipbookCells);
        ImGui::SetNextItemWidth(160.0f);
        if (ImGui::DragInt2("連番の絵（列・行）", cells, 0.05f, 1, maxCells)) {
            flipbook.columns = static_cast<uint32_t>(std::clamp(cells[0], 1, maxCells));
            flipbook.rows = static_cast<uint32_t>(std::clamp(cells[1], 1, maxCells));
            document.MarkChanged("連番の絵のコマを変える");
        }
        UI::Tooltip("テクスチャを列 × 行のコマに分け、左上から右へ、上の行から順に進める（1 × 1 なら分けない）");
        if (flipbook.IsEnabled()) {
            static constexpr std::array<const char*, 3> kModeNames = { "寿命に合わせる", "1 秒のコマ数", "始めに乱数で 1 コマ" };
            int mode = static_cast<int>(flipbook.mode);
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::Combo("コマの進め方", &mode, kModeNames.data(), static_cast<int>(kModeNames.size()))) {
                flipbook.mode = static_cast<ParticleFlipbookMode>(mode);
                document.MarkChanged("コマの進め方を変える");
            }
            UI::Tooltip("寿命に合わせる：生まれてから消えるまでで全部のコマを 1 回進める。1 秒のコマ数：一定の速さで繰り返す");
            if (flipbook.mode == ParticleFlipbookMode::FramesPerSecond) {
                ImGui::SetNextItemWidth(160.0f);
                if (ImGui::DragFloat("1 秒のコマ数", &flipbook.framesPerSecond, 0.1f, 0.0f, 120.0f, "%.1f")) {
                    flipbook.framesPerSecond = (std::max)(flipbook.framesPerSecond, 0.0f);
                    document.MarkChanged("1 秒のコマ数を変える");
                }
            }
            if (flipbook.mode != ParticleFlipbookMode::RandomFrame) {
                if (UI::Widgets::ToggleSwitch("次のコマと混ぜる", &flipbook.blendFrames)) {
                    document.MarkChanged("コマの混ぜを変える");
                }
                UI::Tooltip("今のコマから次のコマへ少しずつ移し、コマの切り替わりをなめらかにする");
            }
        }

        ImGui::SetNextItemWidth(160.0f);
        if (ImGui::DragFloat("柔らかさ", &draw.softness, 0.01f, 0.0f, 20.0f, draw.softness > 0.0f ? "%.2f m" : "なし")) {
            draw.softness = (std::max)(draw.softness, 0.0f);
            document.MarkChanged("柔らかさを変える");
        }
        UI::Tooltip("後ろの物との距離がこの長さより近い所を薄くする。地面や壁に刺さった板の直線の切れ目が消える");
        DrawReceiveLightSetting(document, draw);

        if (desc.backend == ParticleBackend::CPU) {
            if (UI::Widgets::ToggleSwitch("遠い順に描く", &draw.sortByDistance)) {
                document.MarkChanged("並べ替えを変える");
            }
            UI::Tooltip("粒をカメラから遠い順に描く。アルファの粒で、手前の粒が奥の粒に隠れなくなる");
        }
    }

    void VfxEditor::DrawMaterialSettings(VfxEditorDocument& document, VisualEffectEmitterDesc& desc)
    {
        ImGui::TextUnformatted("材質");
        if (InspectorRenderer::DrawAssetRefPicker(AssetType::Material, desc.material)) {
            document.MarkChanged("材質を変える");
        }
        UI::Tooltip("シェーダーグラフの「パーティクル」で作った .mat。空ならエンジンの粒の色（テクスチャ × 粒の色）で描く");
        if (desc.material.path.empty() && desc.material.guid.empty()) {
            return;
        }
        UI::Widgets::ParticleValueFieldSpec spec;
        spec.help = "材質の Particle Custom ノードが読む値。曲線にすると寿命で変わる";
        if (UI::Widgets::ParticleValueField("材質の値 1", desc.draw.custom1, spec)) {
            document.MarkChanged("材質の値 1 を変える");
        }
        if (UI::Widgets::ParticleValueField("材質の値 2", desc.draw.custom2, spec)) {
            document.MarkChanged("材質の値 2 を変える");
        }
    }

    void VfxEditor::DrawEventSettings(VfxEditorDocument& document, VisualEffectEmitterDesc& desc)
    {
        if (UI::Widgets::ToggleSwitch("出来事でだけ出す", &desc.eventOnly)) {
            document.MarkChanged("出来事でだけ出すを変える");
        }
        UI::Tooltip("1 秒の数とバーストでは出さず、ほかの放出元の出来事でだけ粒を出す（花火の 2 段目・雨の跳ね返り）");

        // 出す先に選べるのは、ほかの CPU の放出元
        std::vector<const char*> targetNames;
        for (const VisualEffectEmitterDesc& other : document.data.emitters) {
            if (&other != &desc && other.backend == ParticleBackend::CPU && !other.name.empty()) {
                targetNames.push_back(other.name.c_str());
            }
        }

        static constexpr std::array<const char*, 2> kTriggerNames = { "消えたとき", "床に当たったとき" };
        int removeIndex = -1;
        for (size_t i = 0; i < desc.events.size(); ++i) {
            ParticleEventDesc& event = desc.events[i];
            ImGui::PushID(static_cast<int>(i));
            int trigger = static_cast<int>(event.on);
            ImGui::SetNextItemWidth(130.0f);
            if (ImGui::Combo("##on", &trigger, kTriggerNames.data(), static_cast<int>(kTriggerNames.size()))) {
                event.on = static_cast<ParticleEventTrigger>(trigger);
                document.MarkChanged("出来事のいつを変える");
            }
            UI::Tooltip("この放出元の粒が、いつ出すか");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(130.0f);
            if (ImGui::BeginCombo("##emitter", event.emitter.empty() ? "（出す放出元）" : event.emitter.c_str())) {
                for (const char* name : targetNames) {
                    if (ImGui::Selectable(name, event.emitter == name)) {
                        event.emitter = name;
                        document.MarkChanged("出来事の放出元を変える");
                    }
                }
                ImGui::EndCombo();
            }
            UI::Tooltip("粒を出す放出元（CPU の放出元から選ぶ）");
            ImGui::SameLine();
            if (ImGui::SmallButton("×")) {
                removeIndex = static_cast<int>(i);
            }
            UI::Tooltip("この出来事を消す");

            int count = static_cast<int>(event.count);
            ImGui::SetNextItemWidth(130.0f);
            if (ImGui::DragInt("出す数", &count, 0.2f, 1, static_cast<int>(VisualEffectDocument::kMaxEventCount))) {
                event.count = static_cast<uint32_t>(std::clamp(count, 1, static_cast<int>(VisualEffectDocument::kMaxEventCount)));
                document.MarkChanged("出来事の数を変える");
            }
            ImGui::SetNextItemWidth(130.0f);
            if (ImGui::DragFloat("速さを受け継ぐ", &event.inheritVelocity, 0.01f, -2.0f, 2.0f, "%.2f")) {
                document.MarkChanged("速さを受け継ぐ割合を変える");
            }
            UI::Tooltip("出す粒の速さに、出来事が起きた粒の速さのこの割合を足す");

            const bool targetFound = std::any_of(targetNames.begin(), targetNames.end(),
                [&](const char* name) { return event.emitter == name; });
            if (!targetFound) {
                UI::Hint("出す放出元が見つかりません。ほかの CPU の放出元を選んでください。");
            } else if (event.on == ParticleEventTrigger::FloorHit) {
                UI::Hint("モジュールの「床との衝突」を有効にすると起きます。");
            }
            ImGui::Separator();
            ImGui::PopID();
        }
        if (removeIndex >= 0) {
            desc.events.erase(desc.events.begin() + removeIndex);
            document.MarkChanged("出来事を消す");
        }

        if (desc.events.size() < VisualEffectDocument::kMaxEvents) {
            if (ImGui::Button("＋ 出来事を足す")) {
                ParticleEventDesc event;
                if (!targetNames.empty()) {
                    event.emitter = targetNames.front();
                }
                desc.events.push_back(std::move(event));
                document.MarkChanged("出来事を足す");
            }
            UI::Tooltip("この放出元の粒が消えたとき・床に当たったときに、ほかの放出元から粒を出す");
        }
    }

    void VfxEditor::CommitIfChanged(VfxEditorDocument& document)
    {
        if (document.pendingLabel.empty() || ImGui::IsAnyItemActive() || ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            return;
        }
        document.currentText = VfxEditorDocument::ToText(document.data);
        if (document.currentText != document.committedText) {
            EditorCommandStack::Get().Push(std::make_unique<VfxEditCommand>("エフェクト: " + document.pendingLabel,
                &document, document.committedText, document.currentText));
            document.committedText = document.currentText;
        }
        document.pendingLabel.clear();
    }

    // ---------------------------------------------------------------- インスペクタ

    void VfxEditor::DrawComponentExtra(VisualEffectComponent& effect)
    {
        UI::Separator();
        ImGui::Text("放出元 %zu 本・粒 %u", effect.GetEmitterCount(), AliveCountOf(effect));
        if (!PlaybackStateManager::GetInstance().IsInPlayMode()) {
            UI::Hint("停止中は、選んでいる間だけ再生して見せます。");
        }
        if (ImGui::Button("初めから")) {
            effect.Restart();
            selectionFinishedTime_ = 0.0f;
        }
        ImGui::SameLine();
        const std::filesystem::path file = ResolveEffectFile(effect.GetEffectRef());
        ImGui::BeginDisabled(file.empty());
        if (ImGui::Button("VFX エディタで開く") && !file.empty()) {
            Open(file);
        }
        ImGui::EndDisabled();
    }

    void VfxEditor::DrawParticleExtra(IComponent& particle)
    {
        if (ImGui::Button("エフェクトとして書き出す")) {
            ExportParticle(particle);
        }
        UI::Tooltip("今の設定を放出元 1 本のエフェクト（Application/Assets/Effects/名前.vfx）にして、VFX エディタで開く");
    }
}

#endif // CORE_EDITOR
