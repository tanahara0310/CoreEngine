#include "pch.h"
#include "GameDebugUI.h"

#ifdef CORE_EDITOR
#include "Editor/Command/EditorCommandStack.h"
#include "Editor/External/ProfilerLauncher.h"
#include "Editor/ImGui/DockingUI.h"
#include "Editor/ImGui/EditorTheme.h"
#include "Editor/ImGui/ImGuiManager.h"
#include "Editor/ImGui/ProjectView.h"
#include "Editor/ImGui/Widgets/EditorBars.h"
#include "Editor/ImGui/Widgets/ModalDialog.h"
#include "Editor/Inspector/ComponentInspectors.h"
#include "Editor/Panel/EditorMenuRegistry.h"
#include "Editor/Panel/EditorPanelRegistry.h"
#include "Editor/Scene/ComponentEditing.h"
#include "Editor/Scene/PlayModeController.h"
#include "Editor/Scene/SceneDebugEditor.h"
#include "EngineSystem/EngineSystem.h"
#include "EngineSystem/EngineConfig.h"
#include "EngineSystem/EngineVersion.h"
#include "EngineSystem/PlaybackState.h"
#include "EngineSystem/Relaunch.h"
#include "EngineSystem/Settings/EditorSettingsSubsystem.h"
#include "EngineSystem/Settings/ProjectSettings.h"
#include "GameObject/Component/Core/ComponentFactory.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Scene/SceneManager.h"
#include "Scene/SceneSaveSystem.h"
#include "Script/ScriptHost.h"
#include "Script/ScriptSubsystem.h"
#include "Utility/CommandLine/CommandLine.h"
#include "Utility/FrameRate/FrameRateController.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"
#include "Utility/Profiler/ProfileZone.h"
#include "WinApp/WinApp.h"
#include <imgui.h>
#include <algorithm>
#include <string_view>
#include <shellapi.h>


namespace CoreEngine
{
    namespace
    {
        /// エンジンが描く一番上のメニュー
        constexpr std::string_view kBuiltInMenus[] = {
            "File", "Edit", "GameObject", "Component", "Assets", "Window", "Help",
        };

        /// @brief 実行中のビルド構成の名前
        constexpr const char* BuildConfigName()
        {
#if defined(_DEBUG)
            return "Editor · Debug";
#elif defined(NDEBUG)
            return "Editor · Release";
#else
            return "Editor · Development";
#endif
        }

        /// @brief 同梱ドキュメントの index.html
        std::filesystem::path DocumentationIndex()
        {
            return ProjectPaths::EngineRoot() / "Engine" / "Docs" / "index.html";
        }

        /// @brief 同梱ドキュメントを既定のブラウザで開く
        void OpenDocumentation(const std::filesystem::path& index)
        {
            const HINSTANCE result = ::ShellExecuteW(nullptr, L"open", index.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(result) <= 32) {
                Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System, "{}",
                    "ドキュメントを開けませんでした: " + Logger::GetInstance().PathToUtf8(index));
            }
        }
    }

    void GameDebugUI::Initialize(EngineSystem* engine, DockingUI* dockingUI)
    {
        assert(engine != nullptr);
        engine_ = engine;
        dockingUI_ = dockingUI;

        console_->Initialize();
        console_->SetEngineSystem(engine);

        // スクリーンキャプチャにHWNDを設定
        if (auto* debug = engine->GetDebugSubsystem()) {
            screenCapture_.SetHwnd(debug->GetImGuiManager()->GetHwnd());
        }

        // ロゴは最初のフレームより前に GPU へ載せておく
        if (Editor::EditorLogo* const logo = Logo()) {
            for (const Editor::EditorLogo::Kind kind : { Editor::EditorLogo::Kind::Mark, Editor::EditorLogo::Kind::Horizontal, Editor::EditorLogo::Kind::Stacked }) {
                logo->Texture(kind);
            }
        }

        if (dockingUI_) {
            RegisterWindowsForDocking();
        }

        // 起動の引数で頼まれたら、すべてのシーンと設定を保存し直してから閉じる
        if (CommandLine::HasOption(L"--resave-scenes")) {
            sceneResaveDialog_.StartAndQuit();
        }

        // 単独ウィンドウのドック先は記述子の defaultDock だけが決める。
        // 既定は None なので、指定の無いパネルはフローティングのまま Window メニューから開く。
        // レジストリへ既に積まれているぶんもここでまとめて通知される。
        Editor::EditorPanelRegistry::Get().SetDockRegistrar(
            [this](const Editor::EditorPanelDesc& desc) {
                if (dockingUI_) {
                    dockingUI_->RegisterWindow(desc.id, desc.defaultDock);
                }
            });

        console_->LogInfo("GameDebugUIが正常に初期化されました");
        console_->LogDebug("エンジンシステムが正常に接続されました");
    }

    void GameDebugUI::SetSceneManager(SceneManager* sceneManager)
    {
        sceneManager_ = sceneManager;
    }

    ScopedRegistration GameDebugUI::BindSceneDebugEditor(SceneDebugEditor& sceneDebugEditor)
    {
        sceneDebugEditor_ = &sceneDebugEditor;
        return ScopedRegistration([this, bound = &sceneDebugEditor] {
            if (sceneDebugEditor_ == bound) {
                sceneDebugEditor_ = nullptr;
            }
        });
    }

    void GameDebugUI::Update()
    {
        // メニューバーと他のパネルをまとめて呼び出す
        ShowMainMenuBar();
        UpdateDebugPanels();
    }

    void GameDebugUI::ShowMainMenuBar()
    {
        // 前フレームでリクエストされたキャプチャを処理
        screenCapture_.ProcessPendingCapture();
        pixCapture_.ProcessPendingCapture();
        traceFilePicker_.Update();

        if (!ImGui::BeginMainMenuBar()) {
            return;
        }

        DrawMenuBarLogo();
        ImGui::Dummy(ImVec2(6.0f, 0.0f));

        DrawFileMenu();
        DrawEditMenu();
        DrawGameObjectMenu();
        DrawComponentMenu();
        DrawAssetsMenu();
        Editor::EditorMenuRegistry::Get().DrawExtraMenus(kBuiltInMenus);
        DrawWindowMenu();
        DrawHelpMenu();
        DrawMenuBarChips();

        ImGui::EndMainMenuBar();
    }

    void GameDebugUI::DrawFileMenu()
    {
        if (!ImGui::BeginMenu("File")) {
            return;
        }

        // 再生中はプロジェクトもシーンも開かせない
        const bool editing = PlaybackStateManager::GetInstance().IsEditing();
        constexpr const char* kStopFirst = "再生中は開けません。停止してから開いてください";

        // プロジェクト（切り替えるときはエディタを起動し直す）
        if (ImGui::MenuItem("新しいプロジェクト…", nullptr, false, editing)) {
            OpenProjectBrowser(true);
        }
        if (!editing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", kStopFirst);
        }
        if (ImGui::MenuItem("プロジェクトを開く…", nullptr, false, editing)) {
            OpenProjectBrowser(false);
        }
        if (!editing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", kStopFirst);
        }
        if (ImGui::BeginMenu("最近のプロジェクト", editing)) {
            DrawRecentProjectsMenu();
            ImGui::EndMenu();
        }
        if (!editing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", kStopFirst);
        }

        ImGui::Separator();

        const bool hasScene = sceneDebugEditor_ && !sceneDebugEditor_->GetSceneName().empty();
        if (ImGui::MenuItem("シーンを保存", "Ctrl+S", false, hasScene)) {
            sceneDebugEditor_->SaveScene();
        }

        if (ImGui::MenuItem("新しいシーン…", nullptr, false, editing && sceneManager_ != nullptr)) {
            newSceneName_[0] = '\0';
            newSceneError_.clear();
            showNewSceneDialog_ = true;
        }
        if (sceneManager_ && !editing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", kStopFirst);
        }

        if (sceneManager_ && ImGui::BeginMenu("シーンを開く", editing)) {
            const std::string chosen = sceneOpenMenu_.Draw(sceneManager_->GetAllSceneNames(),
                sceneManager_->GetCurrentSceneName());
            ImGui::EndMenu();
            if (!chosen.empty()) {
                RequestOpenScene(chosen);
            }
        }
        if (sceneManager_ && !editing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", kStopFirst);
        }
        if (ImGui::MenuItem("シーンを探して開く…", "Ctrl+O", false, editing && sceneManager_ != nullptr)) {
            OpenSceneQuickOpen();
        }
        if (sceneManager_ && !editing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", kStopFirst);
        }

        const std::string currentScene = sceneManager_ ? sceneManager_->GetCurrentSceneName() : std::string{};
        const bool canReload = sceneManager_ && sceneManager_->HasScene(currentScene);
        if (ImGui::MenuItem("シーンを再読み込み", nullptr, false, canReload && editing)) {
            sceneManager_->ChangeScene(currentScene);
        }
        if (!editing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", kStopFirst);
        }

        if (ImGui::MenuItem("すべてのシーンと設定を保存し直す…", nullptr, false, editing && sceneManager_ != nullptr)) {
            sceneResaveDialog_.Open();
        }
        if (sceneManager_ && !editing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", kStopFirst);
        }

        ImGui::Separator();

        if (ImGui::MenuItem("ゲームを書き出す…")) {
            gameExportDialog_.Open(sceneDebugEditor_ && sceneDebugEditor_->IsSceneDirty());
        }

        ImGui::Separator();

        if (ImGui::MenuItem("スクリーンショット")) {
            screenCapture_.RequestCapture();
        }

        if (PixCapture::IsPixAvailable()) {
            if (ImGui::MenuItem("PIX GPU キャプチャ")) {
                pixCapture_.RequestCapture();
            }
            if (ImGui::MenuItem("PIX を無効化して再起動")) {
                EngineConfig::SetPixRuntimeAndRestart(false);
            }
        } else {
            ImGui::MenuItem("PIX GPU キャプチャ", nullptr, false, false);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("PIX は現在無効です");
            }
            if (ImGui::MenuItem("PIX を有効化して再起動")) {
                EngineConfig::SetPixRuntimeAndRestart(true);
            }
        }

        Editor::EditorMenuRegistry::Get().DrawItems("File");

        ImGui::Separator();

        if (ImGui::MenuItem("終了", "Alt+F4")) {
            PostQuitMessage(0);
        }

        ImGui::EndMenu();
    }

    void GameDebugUI::DrawEditMenu()
    {
        if (!ImGui::BeginMenu("Edit")) {
            return;
        }

        const auto& commandStack = Editor::EditorCommandStack::Get();
        const std::string undoLabel = commandStack.PeekUndoLabel();
        const std::string redoLabel = commandStack.PeekRedoLabel();
        const std::string undoText = undoLabel.empty() ? "元に戻す" : "元に戻す: " + undoLabel;
        const std::string redoText = redoLabel.empty() ? "やり直す" : "やり直す: " + redoLabel;

        if (ImGui::MenuItem(undoText.c_str(), "Ctrl+Z", false,
            sceneDebugEditor_ && sceneDebugEditor_->CanUndo())) {
            sceneDebugEditor_->Undo();
        }
        if (ImGui::MenuItem(redoText.c_str(), "Ctrl+Y", false,
            sceneDebugEditor_ && sceneDebugEditor_->CanRedo())) {
            sceneDebugEditor_->Redo();
        }

        ImGui::Separator();

        ImGui::MenuItem("Project Settings…", nullptr, &showProjectSettings_);

        Editor::EditorMenuRegistry::Get().DrawItems("Edit");

        ImGui::EndMenu();
    }

    void GameDebugUI::DrawGameObjectMenu()
    {
        if (!ImGui::BeginMenu("GameObject")) {
            return;
        }

        if (ImGui::MenuItem("空のオブジェクトを作成", nullptr, false, sceneDebugEditor_ != nullptr)) {
            sceneDebugEditor_->CreateEmptyObject();
        }
        if (ImGui::BeginMenu("2D", sceneDebugEditor_ != nullptr)) {
            if (ImGui::MenuItem("スプライト")) {
                sceneDebugEditor_->CreateSpriteObject();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("3D", sceneDebugEditor_ != nullptr)) {
            if (ImGui::MenuItem("布")) {
                sceneDebugEditor_->CreateClothObject();
            }
            if (ImGui::MenuItem("デカール")) {
                sceneDebugEditor_->SpawnDecalFromFile(std::string());
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("エフェクト", sceneDebugEditor_ != nullptr)) {
            if (ImGui::MenuItem("パーティクル")) {
                sceneDebugEditor_->CreateParticleObject(ObjectEditing::ParticleKind::Cpu);
            }
            if (ImGui::MenuItem("GPU パーティクル")) {
                sceneDebugEditor_->CreateParticleObject(ObjectEditing::ParticleKind::Gpu);
            }
            if (ImGui::MenuItem("エフェクト（VisualEffect）")) {
                sceneDebugEditor_->CreateEffectObject();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("環境", sceneDebugEditor_ != nullptr)) {
            if (ImGui::MenuItem("局所の霧（FogVolume）")) {
                sceneDebugEditor_->CreateFogVolumeObject();
            }
            if (ImGui::MenuItem("水たまりの範囲（RainPuddleVolume）")) {
                sceneDebugEditor_->CreatePuddleVolumeObject();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("UI", sceneDebugEditor_ != nullptr)) {
            if (ImGui::MenuItem("テキスト")) {
                sceneDebugEditor_->CreateUIObject(ObjectEditing::UIElementKind::Text);
            }
            if (ImGui::MenuItem("画像")) {
                sceneDebugEditor_->CreateUIObject(ObjectEditing::UIElementKind::Image);
            }
            if (ImGui::MenuItem("ボタン（文字付き）")) {
                sceneDebugEditor_->CreateUIObject(ObjectEditing::UIElementKind::Button);
            }
            if (ImGui::MenuItem("パネル")) {
                sceneDebugEditor_->CreateUIObject(ObjectEditing::UIElementKind::Panel);
            }
            if (ImGui::MenuItem("スクロールの一覧")) {
                sceneDebugEditor_->CreateUIObject(ObjectEditing::UIElementKind::ScrollView);
            }
            if (ImGui::MenuItem("ドロップダウン")) {
                sceneDebugEditor_->CreateUIObject(ObjectEditing::UIElementKind::Dropdown);
            }
            if (ImGui::MenuItem("入力欄")) {
                sceneDebugEditor_->CreateUIObject(ObjectEditing::UIElementKind::InputField);
            }
            ImGui::EndMenu();
        }

        ImGui::Separator();

        // 押せないときは理由をツールチップに出す
        std::string reason;
        const bool canEdit = sceneDebugEditor_ && sceneDebugEditor_->CanEditSelectedObject(&reason);
        const auto showReason = [&canEdit, &reason]() {
            if (!canEdit && !reason.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", reason.c_str());
            }
        };
        if (ImGui::MenuItem("複製", "Ctrl+D", false, canEdit)) {
            sceneDebugEditor_->DuplicateSelectedObject();
        }
        showReason();
        if (ImGui::MenuItem("削除", "Del", false, canEdit)) {
            sceneDebugEditor_->DeleteSelectedObject();
        }
        showReason();

        Editor::EditorMenuRegistry::Get().DrawItems("GameObject");

        ImGui::EndMenu();
    }

    void GameDebugUI::DrawAssetsMenu()
    {
        if (!ImGui::BeginMenu("Assets")) {
            return;
        }

        ScriptSubsystem* const script = engine_ ? engine_->GetSubsystem<ScriptSubsystem>() : nullptr;
        if (ImGui::MenuItem("スクリプトを再読み込み", "Ctrl+R", false, script != nullptr)) {
            script->RequestReload();
        }

        Editor::EditorMenuRegistry::Get().DrawItems("Assets");

        ImGui::EndMenu();
    }

    void GameDebugUI::DrawComponentMenu()
    {
        if (!ImGui::BeginMenu("Component")) {
            return;
        }

        GameObject* const selected = sceneDebugEditor_ ? sceneDebugEditor_->GetSelectedObject() : nullptr;
        if (!selected) {
            ImGui::TextDisabled("オブジェクトを選ぶと足せます");
            Editor::EditorMenuRegistry::Get().DrawItems("Component");
            ImGui::EndMenu();
            return;
        }

        const ComponentFactory& factory = ComponentFactory::Get();
        for (const std::string& typeName : factory.GetRegisteredTypeNames()) {
            std::string reason;
            const bool canAdd = ComponentEditing::CanAdd(*selected, typeName, &reason);
            const std::string displayName = Editor::ComponentInspectors::DisplayNameOf(typeName);

            if (ImGui::MenuItem(displayName.c_str(), nullptr, false, canAdd)) {
                ComponentEditing::Add(*selected, typeName);
            }
            if (!canAdd && !reason.empty()
                && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", reason.c_str());
            }
        }

        Editor::EditorMenuRegistry::Get().DrawItems("Component");

        ImGui::EndMenu();
    }

    void GameDebugUI::DrawHelpMenu()
    {
        if (!ImGui::BeginMenu("Help")) {
            return;
        }

        const std::filesystem::path documentation = DocumentationIndex();
        std::error_code ec;
        const bool hasDocumentation = std::filesystem::is_regular_file(documentation, ec);
        if (ImGui::MenuItem("ドキュメントを開く", nullptr, false, hasDocumentation)) {
            OpenDocumentation(documentation);
        }
        if (!hasDocumentation && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("ドキュメントが見つかりません\n%s", Logger::GetInstance().PathToUtf8(documentation).c_str());
        }
        if (Editor::EditorPanel* keyConfig = Editor::EditorPanelRegistry::Get().Find("Key Config")) {
            if (ImGui::MenuItem("キー操作を見る")) {
                keyConfig->visible = true;
            }
        }
        if (ImGui::MenuItem("バージョン情報")) {
            showAboutWindow_ = true;
        }

        Editor::EditorMenuRegistry::Get().DrawItems("Help");

        ImGui::EndMenu();
    }

    void GameDebugUI::DrawMenuBarChips()
    {
        namespace Theme = Editor::Theme;

        const std::string project = ProjectSettings::Get().GetProjectName();
        const std::string scene = sceneManager_ ? sceneManager_->GetCurrentSceneName() : std::string{};
        const char* const build = BuildConfigName();
        const bool inPlayMode = PlaybackStateManager::GetInstance().IsInPlayMode();
        constexpr const char* kPlayMode = "Play Mode";
        const float spacing = ImGui::GetStyle().ItemSpacing.x;

        float width = UI::Bar::ChipWidth(build) + UI::Bar::ChipWidth(project.c_str()) + spacing;
        if (!scene.empty()) {
            width += UI::Bar::ChipWidth(scene.c_str()) + spacing;
        }
        if (inPlayMode) {
            width += UI::Bar::ChipWidth(kPlayMode) + spacing;
        }

        const float x = ImGui::GetWindowWidth() - width - 10.0f;
        if (x > ImGui::GetCursorPosX()) {
            ImGui::SetCursorPosX(x);
        }

        if (inPlayMode) {
            UI::Bar::Chip(kPlayMode, Theme::kWarm, Theme::WithAlpha(Theme::kWarm, 0.6f));
        }
        UI::Bar::Chip(project.c_str(), Theme::kAccentHover, Theme::WithAlpha(Theme::kAccentHover, 0.45f));
        if (ImGui::IsItemHovered()) {
            const std::u8string folder = ProjectPaths::ProjectRoot().u8string();
            ImGui::SetTooltip("開いているプロジェクト\n%s", std::string(folder.begin(), folder.end()).c_str());
        }
        if (!scene.empty()) {
            UI::Bar::Chip(scene.c_str(), Theme::kTextDim, Theme::kOutline);
        }
        UI::Bar::Chip(build, Theme::kOk, Theme::WithAlpha(Theme::kOk, 0.35f));
    }

    void GameDebugUI::DrawWindowMenu()
    {
        // すべてのパネルを用途別サブメニューへ振り分ける。
        // パネルが増えても一覧が縦に伸び続けないようにするため、
        // 直下に並べるのは「常に使うもの」だけに絞る。
        {
            if (ImGui::BeginMenu("Window")) {

                auto& registry = Editor::EditorPanelRegistry::Get();

                // Inspector タブを group で絞ってサブメニューへ並べる
                const auto tabMenu = [&registry](Editor::PanelGroup group, const char* label) {
                    const bool hasAny = registry.Any(Editor::PanelPlacement::InspectorTab,
                        [group](const Editor::EditorPanel& p) { return p.desc.group == group; });
                    if (!hasAny || !ImGui::BeginMenu(label)) {
                        return;
                    }
                    registry.ForEach(Editor::PanelPlacement::InspectorTab,
                        [group](Editor::EditorPanel& p) {
                            if (p.desc.group != group) { return; }
                            ImGui::MenuItem(p.Id().c_str(), nullptr, &p.visible);
                        });
                    ImGui::EndMenu();
                    };

                // グループごとの追加項目（そのグループにしか無いもの）
                const auto drawExtra = [&](Editor::PanelGroup group) -> std::function<void()> {
                    switch (group) {
                    case Editor::PanelGroup::General:
                        return [this]() {
                            ImGui::MenuItem("Hierarchy", nullptr, &showHierarchy_);
                            ImGui::MenuItem("Inspector", nullptr, &showInspector_);
                            ImGui::MenuItem("Console", nullptr, &showConsole_);
                            if (ProjectView* const projectView = FindProjectView()) {
                                bool visible = projectView->IsVisible();
                                if (ImGui::MenuItem("Project", nullptr, &visible)) {
                                    projectView->SetVisible(visible);
                                }
                            }
                            };
                    case Editor::PanelGroup::Analysis:
                        return [this, &tabMenu]() {
                            tabMenu(Editor::PanelGroup::Analysis, "Engine Stats");
                            ImGui::Separator();
                            DrawProfilerMenuItems();
                            };
                    case Editor::PanelGroup::Editor:
                        return [this]() {
                            ImGui::MenuItem("Project Settings", nullptr, &showProjectSettings_);
                            };
                    default:
                        return nullptr;
                    }
                    };

                // 並び順は kPanelGroupOrder に一本化する
                for (const auto& [group, groupLabel] : Editor::kPanelGroupOrder) {
                    DrawPanelGroupMenu(group, groupLabel, drawExtra(group));
                }

                // ── アプリ固有のエディタ ──
                tabMenu(Editor::PanelGroup::Application, "Application");

                Editor::EditorMenuRegistry::Get().DrawItems("Window");

                ImGui::Separator();

                // ── 画面・レイアウト操作 ──
                if (ImGui::BeginMenu("Layout")) {
                    if (auto* winApp = engine_ ? engine_->GetWinApp() : nullptr) {
                        bool fullscreen = winApp->IsFullscreen();
                        if (ImGui::MenuItem("全画面表示", "Alt+Enter", &fullscreen)) {
                            winApp->SetFullscreen(fullscreen);
                        }
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("タイトルバーとタスクバーを隠して画面全体に表示します");
                        }
                    }

                    ImGui::MenuItem("エディタUIを隠す", "F11", false, false);

                    ImGui::Separator();

                    ImGui::MenuItem("ゲーム画面のみのウィンドウ", nullptr, &showStandaloneGameWindow_);
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip(
                            "エディタUIを一切含まない独立ウィンドウを開きます。\n"
                            "Release ビルドと同じ見た目を Development のまま確認できます。");
                    }

                    ImGui::Separator();

                    if (ImGui::MenuItem("レイアウトを初期化")) {
                        if (dockingUI_) {
                            dockingUI_->RequestResetLayout();
                        }
                    }
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("すべてのパネルを既定位置へ戻します");
                    }
                    ImGui::EndMenu();
                }

                ImGui::EndMenu();
            }
        }
    }

    void GameDebugUI::DrawProfilerMenuItems()
    {
        std::error_code error;
        const std::filesystem::path profiler = Editor::ProfilerExecutablePath();
        const bool available = std::filesystem::is_regular_file(profiler, error);
        const auto missingTooltip = [&profiler]() {
            ImGui::SetTooltip("CoreEngine Profiler が見つかりません（CoreEngineProfiler をビルドしてください）\n%s",
                Logger::GetInstance().PathToUtf8(profiler).c_str());
        };

#if CORE_TRACY_ENABLED
        const bool canConnect = available;
        const char* const connectTooltip = "CoreEngine Profiler を開いて、このエディタへつなぎます（もう開いていれば前へ出します）";
#else
        const bool canConnect = false;
        const char* const connectTooltip = "このビルドは Tracy を外しているので、つなげません（CORE_NO_TRACY）";
#endif
        if (ImGui::MenuItem("プロファイラーを開く", "Ctrl+7", false, canConnect)) {
            Editor::OpenProfiler();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            if (!available) {
                missingTooltip();
            } else {
                ImGui::SetTooltip("%s", connectTooltip);
            }
        }

        if (ImGui::MenuItem("記録を開く…", nullptr, false, available && !traceFilePicker_.IsOpen())) {
            DebugSubsystem* const debug = engine_ ? engine_->GetDebugSubsystem() : nullptr;
            ImGuiManager* const imGui = debug ? debug->GetImGuiManager() : nullptr;
            traceFilePicker_.Open(imGui ? imGui->GetHwnd() : nullptr);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            if (!available) {
                missingTooltip();
            } else {
                ImGui::SetTooltip("保存した記録（.tracy）を選んで、CoreEngine Profiler で開きます");
            }
        }
    }

    ProjectView* GameDebugUI::FindProjectView() const
    {
        DebugSubsystem* const debug = engine_ ? engine_->GetDebugSubsystem() : nullptr;
        ImGuiManager* const imGui = debug ? debug->GetImGuiManager() : nullptr;
        return imGui ? imGui->GetProjectView() : nullptr;
    }

    void GameDebugUI::HandleShortcuts()
    {
        // テキスト入力中は文字として扱う
        if (ImGui::GetIO().WantTextInput) {
            return;
        }

        // 再生（停止）・一時停止・コマ送り
        auto& playback = PlaybackStateManager::GetInstance();
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_P, ImGuiInputFlags_RouteGlobal)) {
            if (playback.IsInPlayMode()) {
                playback.Stop();
            } else {
                playback.Play();
            }
        }
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_P, ImGuiInputFlags_RouteGlobal)) {
            playback.TogglePause();
        }
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Alt | ImGuiKey_P, ImGuiInputFlags_RouteGlobal)) {
            playback.RequestStep();
        }
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_L, ImGuiInputFlags_RouteGlobal)) {
            if (dockingUI_) {
                dockingUI_->RequestResetLayout();
            }
        }
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_R, ImGuiInputFlags_RouteGlobal)) {
            if (auto* script = engine_ ? engine_->GetSubsystem<ScriptSubsystem>() : nullptr) {
                script->RequestReload();
            }
        }
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_O, ImGuiInputFlags_RouteGlobal)) {
            OpenSceneQuickOpen();
        }
#if CORE_TRACY_ENABLED
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_7, ImGuiInputFlags_RouteGlobal)) {
            Editor::OpenProfiler();
        }
#endif
    }

    void GameDebugUI::OpenSceneQuickOpen()
    {
        if (!sceneManager_ || !PlaybackStateManager::GetInstance().IsEditing()) {
            return;
        }
        sceneQuickOpen_.Open(sceneManager_->GetAllSceneNames(), sceneManager_->GetCurrentSceneName());
    }

    void GameDebugUI::RefreshEditorStatus()
    {
        if (!dockingUI_) {
            return;
        }

        EditorStatus status;
        if (auto* frameRate = engine_ ? engine_->GetService<FrameRateController>() : nullptr) {
            status.fps = frameRate->GetCurrentFPS();
        }
        if (sceneDebugEditor_) {
            status.sceneName = sceneDebugEditor_->GetSceneName();
            status.sceneSaved = !sceneDebugEditor_->IsSceneDirty();
            status.prefabMode = sceneDebugEditor_->GetPrefabModeFileName();
        }
        if (sceneManager_ && status.sceneName.empty()) {
            status.sceneName = sceneManager_->GetCurrentSceneName();
        }
        if (auto* script = engine_ ? engine_->GetSubsystem<ScriptSubsystem>() : nullptr) {
            const ScriptSubsystem::Status& scriptStatus = script->GetStatus();
            status.scriptState = scriptStatus.state;
            status.scriptStaleFiles = scriptStatus.staleFiles;
            status.scriptTypeCount = scriptStatus.typeCount;
            if (const ScriptHost* const host = script->GetHost()) {
                status.scriptUpdateMs = host->GetFrameStats().updateMs;
                status.scriptComponents = host->GetFrameStats().liveComponents;
            }
        }
        status.undoCount = Editor::EditorCommandStack::Get().GetUndoCount();

        const auto& playback = PlaybackStateManager::GetInstance();
        status.playback = playback.GetState();
        if (playModeController_) {
            status.snapshotObjects = playModeController_->GetSnapshotObjectCount();
            status.snapshotSeconds = playModeController_->GetCaptureSeconds();
            status.playTime = playModeController_->GetPlayTime();
        }

        // スクリプトが「全部通った」から外れたら（失敗・前の版で動作）、エラーの行が見えるよう Console を前に出す
        if (lastScriptState_ == ScriptBuildState::Ok && status.scriptState != ScriptBuildState::Ok) {
            showConsole_ = true;
            console_->RequestFocus();
        }
        lastScriptState_ = status.scriptState;

        dockingUI_->SetStatus(status);
    }

    void GameDebugUI::DrawAboutWindow()
    {
        if (!showAboutWindow_) {
            return;
        }

        ImGui::SetNextWindowSize(ImVec2(360.0f, 0.0f), ImGuiCond_FirstUseEver);
        if (auto w = UI::Scope::WindowScope("バージョン情報", &showAboutWindow_,
            ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize)) {
            Editor::EditorLogo* const logo = Logo();
            if (const ImTextureID texture = logo ? logo->Texture(Editor::EditorLogo::Kind::Horizontal) : 0) {
                const float height = ImGui::GetFontSize() * 3.0f;
                ImGui::Image(texture, ImVec2(height * logo->Aspect(Editor::EditorLogo::Kind::Horizontal), height));
            } else {
                ImGui::TextColored(Editor::Theme::kAccentHover, "CoreEngine");
            }
            ImGui::Separator();
            ImGui::Text("バージョン: v%s", kEngineVersion);
            ImGui::Text("ビルド構成: %s", BuildConfigName());
            ImGui::Text("Dear ImGui: %s", IMGUI_VERSION);
            if (auto* script = engine_ ? engine_->GetSubsystem<ScriptSubsystem>() : nullptr) {
                ImGui::Text("スクリプトの型: %zu", script->GetStatus().typeCount);
            }
            ImGui::Text("コンポーネントの型: %zu", ComponentFactory::Get().GetRegisteredCount());
        }
    }

    void GameDebugUI::DrawNewSceneDialog()
    {
        UI::DrawModalDialog({ .title = "新しいシーン", .width = 380.0f, .commitLabel = "作成",
                              .show = &showNewSceneDialog_, .error = &newSceneError_ },
            [this] {
                UI::Hint("Application/Assets/Scenes の下にフォルダを作り、その場で開きます。");
                ImGui::Separator();

                UI::InputText("名前", newSceneName_, sizeof(newSceneName_));
                ImGui::RadioButton("空", &newSceneTemplate_, 0);
                UI::SameLine();
                ImGui::RadioButton("基本（太陽と床）", &newSceneTemplate_, 1);
                UI::SameLine();
                ImGui::RadioButton("2D", &newSceneTemplate_, 2);
                ImGui::RadioButton("機能テスト", &newSceneTemplate_, 3);
                UI::SameLine();
                ImGui::RadioButton("機能テスト（エフェクト）", &newSceneTemplate_, 4);
                if (newSceneTemplate_ == 2) {
                    UI::Hint("平行投影のカメラを正面に置き、背景を単色にし、指定した色がそのまま出る見た目にします（床と雲もなし）。");
                } else if (newSceneTemplate_ == 3) {
                    UI::Hint("1m のマス目と数字を描いたマゼンタの床と、高さの目盛りの壁を置きます（空と雲はなし）。");
                } else if (newSceneTemplate_ == 4) {
                    UI::Hint("機能テストの床と壁を、光るエフェクトの色が分かる暗いマゼンタにします。");
                }
                return false;
            },
            [this] {
                std::string error;
                if (!SceneSaveSystem::IsValidSceneName(newSceneName_, &error)) {
                    newSceneError_ = error;
                    return false;
                }
                newSceneError_.clear();
                return true;
            },
            [this] { RequestCreateScene(newSceneName_, newSceneTemplate_); });
    }

    void GameDebugUI::DrawUnsavedChangesDialog()
    {
        constexpr const char* kTitle = "保存していない変更があります";
        const bool waiting = pendingSceneAction_ != PendingSceneAction::None;
        if (waiting && !ImGui::IsPopupOpen(kTitle)) {
            ImGui::OpenPopup(kTitle);
        }

        if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            return;
        }

        UI::Hint("このシーンの変更はまだ保存されていません。");
        ImGui::Separator();

        if (ImGui::Button("保存して続ける")) {
            ImGui::CloseCurrentPopup();
            if (!sceneDebugEditor_ || sceneDebugEditor_->SaveScene()) {
                RunPendingSceneAction();
            } else {
                // 保存できなかった（外の変更とぶつかったなど）ので、待たせていた操作はやめる
                pendingSceneAction_ = PendingSceneAction::None;
                pendingSceneName_.clear();
                pendingProjectFolder_.clear();
            }
        }
        UI::SameLine();
        if (ImGui::Button("保存せずに続ける")) {
            ImGui::CloseCurrentPopup();
            RunPendingSceneAction();
        }
        UI::SameLine();
        if (ImGui::Button("やめる")) {
            pendingSceneAction_ = PendingSceneAction::None;
            pendingSceneName_.clear();
            pendingProjectFolder_.clear();
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }

    void GameDebugUI::RequestOpenScene(const std::string& name)
    {
        if (!sceneManager_) {
            return;
        }
        if (sceneDebugEditor_ && sceneDebugEditor_->IsSceneDirty()) {
            pendingSceneAction_ = PendingSceneAction::Open;
            pendingSceneName_ = name;
            return;
        }
        sceneManager_->ChangeScene(name);
    }

    void GameDebugUI::RequestCreateScene(const std::string& name, int templateIndex)
    {
        if (!sceneManager_) {
            return;
        }
        if (sceneDebugEditor_ && sceneDebugEditor_->IsSceneDirty()) {
            pendingSceneAction_ = PendingSceneAction::Create;
            pendingSceneName_ = name;
            pendingSceneTemplate_ = templateIndex;
            return;
        }
        CreateAndOpenScene(name, templateIndex);
    }

    void GameDebugUI::RunPendingSceneAction()
    {
        const PendingSceneAction action = pendingSceneAction_;
        const std::string name = pendingSceneName_;
        const std::filesystem::path projectFolder = pendingProjectFolder_;
        pendingSceneAction_ = PendingSceneAction::None;
        pendingSceneName_.clear();
        pendingProjectFolder_.clear();

        switch (action) {
        case PendingSceneAction::Open:
            if (sceneManager_) {
                sceneManager_->ChangeScene(name);
            }
            break;
        case PendingSceneAction::Create:
            CreateAndOpenScene(name, pendingSceneTemplate_);
            break;
        case PendingSceneAction::SwitchProject:
            Relaunch::RequestProject(projectFolder);
            break;
        default:
            break;
        }
    }

    bool GameDebugUI::CreateAndOpenScene(const std::string& name, int templateIndex)
    {
        if (!sceneManager_) {
            return false;
        }

        SceneSaveSystem::SceneTemplate kind = SceneSaveSystem::SceneTemplate::Basic;
        if (templateIndex == 0) {
            kind = SceneSaveSystem::SceneTemplate::Empty;
        } else if (templateIndex == 2) {
            kind = SceneSaveSystem::SceneTemplate::Game2D;
        } else if (templateIndex == 3) {
            kind = SceneSaveSystem::SceneTemplate::Test;
        } else if (templateIndex == 4) {
            kind = SceneSaveSystem::SceneTemplate::TestEffects;
        }

        std::string error;
        if (!SceneSaveSystem::CreateScene(name, kind, &error)) {
            newSceneError_ = error;
            showNewSceneDialog_ = true;   // 窓を開き直して理由を見せる
            return false;
        }

        // 作ったシーンはその場で開けるようにする（再起動を待たせない）
        sceneManager_->RegisterDataScene(name);
        sceneManager_->ChangeScene(name);
        return true;
    }

    Editor::EditorLogo* GameDebugUI::Logo()
    {
        if (!logo_) {
            if (GraphicsCore* const graphics = engine_ ? engine_->GetService<GraphicsCore>() : nullptr) {
                logo_ = std::make_unique<Editor::EditorLogo>(*graphics);
            }
        }
        return logo_.get();
    }

    void GameDebugUI::DrawMenuBarLogo()
    {
        Editor::EditorLogo* const logo = Logo();
        const ImTextureID texture = logo ? logo->Texture(Editor::EditorLogo::Kind::Mark) : 0;
        if (texture == 0) {
            ImGui::TextColored(Editor::Theme::kAccentHover, "CoreEngine");
            return;
        }

        // 絵は描画リストへ置き、メニューの並びには幅だけを空けて取る
        const float height = ImGui::GetFontSize() * 1.2f;
        const float width = height * logo->Aspect(Editor::EditorLogo::Kind::Mark);
        const ImVec2 min(ImGui::GetCursorScreenPos().x, ImGui::GetWindowPos().y + (ImGui::GetWindowHeight() - height) * 0.5f);
        ImGui::GetWindowDrawList()->AddImage(texture, min, ImVec2(min.x + width, min.y + height));
        ImGui::Dummy(ImVec2(width, ImGui::GetFrameHeight()));
        ImGui::SetItemTooltip("CoreEngine v%s", kEngineVersion);
    }

    void GameDebugUI::OpenProjectBrowser(bool newProject)
    {
        WinApp* const winApp = engine_ ? engine_->GetWinApp() : nullptr;
        if (!projectThumbnails_) {
            if (GraphicsCore* const graphics = engine_ ? engine_->GetService<GraphicsCore>() : nullptr) {
                projectThumbnails_ = std::make_unique<Editor::ProjectThumbnails>(*graphics);
            }
        }
        projectList_.Load();
        projectBrowser_ = std::make_unique<Editor::ProjectBrowser>(
            projectList_, winApp ? winApp->GetHwnd() : nullptr, ProjectPaths::ProjectRoot());
        projectBrowser_->SetThumbnails(projectThumbnails_.get());
        projectBrowser_->SetLogo(Logo());
        if (newProject) {
            projectBrowser_->ShowNewProject();
        }
    }

    void GameDebugUI::DrawProjectBrowser()
    {
        constexpr const char* kTitle = "プロジェクト";
        if (!projectBrowser_) {
            return;
        }
        if (!ImGui::IsPopupOpen(kTitle)) {
            ImGui::OpenPopup(kTitle);
        }

        // 画面の真ん中に、ランチャーと同じ大きさと地の色で出す
        const float fontSize = ImGui::GetFontSize();
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const ImVec2 size(std::min(viewport->WorkSize.x - fontSize * 2.0f, fontSize * 92.0f),
                          std::min(viewport->WorkSize.y - fontSize * 2.0f, fontSize * 56.0f));
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(size, ImGuiCond_Appearing);
        ImGui::PushStyleColor(ImGuiCol_PopupBg, Editor::Theme::kWindow);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        // 削除の確認窓を出している間と、ごみ箱へ移している間は × も Esc も効かない
        const bool busy = projectBrowser_->IsBusy();
        bool open = true;
        const bool visible = ImGui::BeginPopupModal(kTitle, busy ? nullptr : &open,
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        if (!visible) {
            // × で閉じたときだけ中身を捨てる
            if (!open) {
                projectBrowser_.reset();
            }
            return;
        }

        projectBrowser_->Draw();

        // 開くプロジェクトが決まるか、Esc で閉じる
        const std::filesystem::path chosen = projectBrowser_->TakeChosen();
        const bool escape = !busy && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        const bool close = !chosen.empty() || escape;
        if (close) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();

        if (close) {
            projectBrowser_.reset();
            if (!chosen.empty()) {
                RequestSwitchProject(chosen);
            }
        }
    }

    void GameDebugUI::DrawRecentProjectsMenu()
    {
        // サブメニューが開いたときに一覧を読み直す
        if (ImGui::IsWindowAppearing()) {
            projectList_.Load();
            recentProjects_ = projectList_.Collect();
        }

        // 名前と場所を、最近開いた順に 10 件まで並べる
        constexpr size_t kMaxItems = 10;
        const std::filesystem::path current = ProjectPaths::ProjectRoot();
        for (size_t i = 0; i < recentProjects_.size() && i < kMaxItems; ++i) {
            const Editor::ProjectEntry& entry = recentProjects_[i];
            const bool isCurrent = Editor::ProjectList::IsSameFolder(entry.folder, current);
            const std::u8string folderText = entry.folder.u8string();
            const std::string folder(folderText.begin(), folderText.end());

            ImGui::PushID(static_cast<int>(i));
            if (ImGui::MenuItem(entry.name.c_str(), folder.c_str(), isCurrent, !isCurrent && !entry.missing)) {
                RequestSwitchProject(entry.folder);
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                if (isCurrent) {
                    ImGui::SetTooltip("開いているプロジェクトです");
                } else if (entry.missing) {
                    ImGui::SetTooltip("フォルダが見つかりません");
                }
            }
            ImGui::PopID();
        }
        if (recentProjects_.empty()) {
            ImGui::TextDisabled("まだありません");
        }
    }

    void GameDebugUI::RequestSwitchProject(const std::filesystem::path& folder)
    {
        if (Editor::ProjectList::IsSameFolder(folder, ProjectPaths::ProjectRoot())) {
            return;
        }
        if (sceneDebugEditor_ && sceneDebugEditor_->IsSceneDirty()) {
            pendingSceneAction_ = PendingSceneAction::SwitchProject;
            pendingProjectFolder_ = folder;
            return;
        }
        Relaunch::RequestProject(folder);
    }

    void GameDebugUI::DrawPanelGroupMenu(Editor::PanelGroup group, const char* label,
        const std::function<void()>& extraContent)
    {
        auto& registry = Editor::EditorPanelRegistry::Get();

        // 単独ウィンドウとして開けるものだけを集める
        //（SettingsSection は Project Settings ウィンドウ内なのでここには出さない）
        const auto hasWindow = [&registry, group] {
            return registry.Any(Editor::PanelPlacement::Window,
                [group](const Editor::EditorPanel& p) { return p.desc.group == group; });
            };

        // 中身が何も無いグループはメニュー項目自体を出さない（空のサブメニューを作らない）
        if (!extraContent && !hasWindow()) {
            return;
        }

        if (!ImGui::BeginMenu(label)) {
            return;
        }

        if (extraContent) {
            extraContent();
            if (hasWindow()) {
                ImGui::Separator();
            }
        }

        registry.ForEach(Editor::PanelPlacement::Window, [group](Editor::EditorPanel& panel) {
            if (panel.desc.group != group) { return; }
            ImGui::MenuItem(panel.Id().c_str(), nullptr, &panel.visible);
            });

        ImGui::EndMenu();
    }

    void GameDebugUI::UpdateDebugPanels()
    {
        HandleShortcuts();

        {
            CORE_PROFILE_ZONE("Hierarchy");
            DrawHierarchyPanel();
        }
        {
            CORE_PROFILE_ZONE("Inspector");
            DrawInspectorPanel();
        }
        {
            CORE_PROFILE_ZONE("Panels");
            DrawPanelWindows();
        }
        {
            CORE_PROFILE_ZONE("Settings Dialogs");
            projectSettings_.Draw(showProjectSettings_);
            DrawAboutWindow();
            DrawNewSceneDialog();
        }
        {
            CORE_PROFILE_ZONE("ProjectBrowser");
            DrawProjectBrowser();
        }
        {
            CORE_PROFILE_ZONE("Scene Dialogs");
            gameExportDialog_.Draw();
            sceneResaveDialog_.Draw(sceneManager_, sceneDebugEditor_,
                engine_ ? engine_->GetSubsystem<EditorSettingsSubsystem>() : nullptr);
            sceneFileDialogs_.Draw(sceneDebugEditor_);
            if (const std::string chosen = sceneQuickOpen_.Draw(); !chosen.empty()) {
                RequestOpenScene(chosen);
            }
            DrawUnsavedChangesDialog();
        }

        if (showConsole_) {
            CORE_PROFILE_ZONE("Console");
            ShowConsoleUI();
        }

        if (dockingUI_) {
            CORE_PROFILE_ZONE("StatusBar");
            dockingUI_->DrawStatusBar();
        }
    }

    void GameDebugUI::DrawHierarchyPanel()
    {
        if (!showHierarchy_) return;

        if (auto w = UI::Scope::WindowScope("Hierarchy")) {
            if (sceneDebugEditor_) {
                sceneDebugEditor_->HandleSelectionShortcuts();
            }
            Editor::EditorPanel* content = Editor::EditorPanelRegistry::Get()
                .FindFirst(Editor::PanelPlacement::HierarchyContent);
            if (content && content->desc.draw) {
                content->desc.draw();
            } else {
                UI::Hint("シーンが読み込まれていません");
            }
        }
    }

    void GameDebugUI::DrawInspectorPanel()
    {
        if (!showInspector_) return;

        if (auto w = UI::Scope::WindowScope("Inspector")) {
            if (auto tabBar = UI::Scope::TabBarScope("##InspectorTabs", ImGuiTabBarFlags_AutoSelectNewTabs)) {
                // Object タブ（常時表示、閉じるボタンなし）
                // シーンのオブジェクトを選んでいればそのプロパティを表示する
                if (auto tab = UI::Scope::TabItemScope("Object")) {
                    Editor::EditorPanel* object = Editor::EditorPanelRegistry::Get()
                        .FindFirst(Editor::PanelPlacement::InspectorObject);
                    ProjectView* const projectView = FindProjectView();

                    // Project でアセットを選び直したら、シーンの選択を外してアセットを出す
                    if (projectView && projectView->GetSelectionClickCount() != seenAssetClickCount_) {
                        seenAssetClickCount_ = projectView->GetSelectionClickCount();
                        if (sceneDebugEditor_ && !projectView->GetSelectedAsset().empty()) {
                            sceneDebugEditor_->ClearSelection();
                        }
                    }
                    const bool hasObject = sceneDebugEditor_ && sceneDebugEditor_->HasSelection();

                    if (!hasObject && projectView && !projectView->GetSelectedAsset().empty()) {
                        // シーンのオブジェクトを選んでいないときは、Project で選んだアセットを出す
                        projectView->DrawSelectedAssetInspector();
                    } else if (object && object->desc.draw) {
                        object->desc.draw();
                    } else {
                        UI::Hint("シーンが読み込まれていません");
                    }
                }

                // 登録されたタブ（×ボタンで閉じられる）
                Editor::EditorPanelRegistry::Get().ForEach(Editor::PanelPlacement::InspectorTab,
                    [](Editor::EditorPanel& entry) {
                        if (!entry.visible) return;
                        if (auto tab = UI::Scope::TabItemScope(entry.Id().c_str(), &entry.visible)) {
                            if (entry.desc.draw) entry.desc.draw();
                        }
                    });
            }
        }
    }

    void GameDebugUI::ShowConsoleUI()
    {
        console_->SetVisible(showConsole_);
        console_->Draw();
        // exit コマンドで閉じたときはメニューの表示もそろえる
        showConsole_ = console_->IsVisible();
    }

    void GameDebugUI::DrawPanelWindows()
    {
        Editor::EditorPanelRegistry::Get().ForEach(Editor::PanelPlacement::Window,
            [](Editor::EditorPanel& panel) {
                if (!panel.visible) return;
                // フローティングで開くので初回サイズを与える
                ImGui::SetNextWindowSize(
                    ImVec2(panel.desc.defaultWidth, panel.desc.defaultHeight),
                    ImGuiCond_FirstUseEver);
                CORE_PROFILE_ZONE_TRANSIENT(panel.Id().c_str());
                if (ImGui::Begin(panel.Id().c_str(), &panel.visible)) {
                    if (panel.desc.draw) panel.desc.draw();
                }
                ImGui::End();
            });
    }

    void GameDebugUI::RegisterWindowsForDocking()
    {
        if (!dockingUI_) return;

        // 常設パネルの既定位置（モック① の標準レイアウト）
        dockingUI_->RegisterWindow("Hierarchy", Editor::DockArea::LeftTop);
        dockingUI_->RegisterWindow("Project", Editor::DockArea::LeftBottom);
        dockingUI_->RegisterWindow("Inspector", Editor::DockArea::Right);
        dockingUI_->RegisterWindow(consoleWindow, Editor::DockArea::Bottom);
    }
}
#endif // CORE_EDITOR
