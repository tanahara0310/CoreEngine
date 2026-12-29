#include "pch.h"
#include "Editor/Panel/EditorPanelRegistry.h"
#include "DebugSubsystem.h"

#ifdef CORE_EDITOR

#include "../EngineSystem.h"
#include "EngineProfileScope.h"
#include "Editor/Inspector/ComponentInspectors.h"
#include "Editor/Scene/EditorSceneAccess.h"
#include "Editor/Scene/SceneDebugEditor.h"
#include "Editor/Scene/SceneOverlayOcclusion.h"
#include "../EngineConfig.h"
#include "../Settings/EditorSettingsSubsystem.h"
#include "Editor/ImGui/EditorSettingsPanel.h"
#include "Editor/ImGui/SceneSettingsPanel.h"
#include "Editor/ImGui/UpscalingPanel.h"
#include "Utility/CVar/CVarRegistry.h"
#include "Utility/Event/EventBus.h"
#include "Utility/Tween/TweenManager.h"

#include "WinApp/WinApp.h"
#include "Utility/Logger/Logger.h"
#include "Threading/ThreadPool.h"
#include "Graphics/Render/Render.h"
#include "Graphics/PostEffect/Effect/PostEffectManager.h"
#include "Graphics/Render/RenderingTechnique/RenderingTechniqueManager.h"
#include "Graphics/RayTracing/RayTracingShadowManager.h"
#include "Graphics/Render/Pass/GBufferPass.h"
#include "Graphics/Render/Pass/DeferredLightingPass.h"
#include "Graphics/Render/Pass/GeometryPass.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Debug/GpuProfileZone.h"
#include "Utility/Profiler/ProfileZone.h"
#include "Graphics/Texture/TextureManager.h"
#include "Graphics/Model/ModelManager.h"
#include "Graphics/Water/WaterSettingsMigration.h"
#include "Graphics/Render/Render.h"
#include "Graphics/PostEffect/Effect/PostEffectManager.h"
#include "Diagnostics/EngineStats.h"
#include "Graphics/Render/RenderDomainContext.h"
#include "Graphics/Render/RenderTarget/RenderTargetManager.h"
#include "Input/InputManager.h"
#include "Scene/SceneManager.h"
#include "Scene/SceneSaveSystem.h"
#include "Collision/CollisionLayer.h"
#include "GameObject/GameObjectTags.h"
#include "EngineSystem/Settings/ProjectSettings.h"
#include "Editor/ImGui/EditorTheme.h"
#include "Editor/Launcher/ProjectThumbnails.h"
#include "Editor/ShaderGraph/ShaderGraphEditor.h"
#include "Editor/Animation/AnimatorEditor.h"
#include "Editor/Vfx/VfxEditor.h"
#include "Editor/ImGui/Wrappers/ImGuiInput.h"
#include "EngineSystem/Startup/SplashScreen.h"
#include "Utility/Path/ProjectPaths.h"
#include "Utility/String/CopyToBuffer.h"
#include <algorithm>
#include <chrono>
#include <cwctype>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <vector>
#include <imgui.h>

namespace CoreEngine
{
    namespace
    {
        /// @brief ゲーム画面の最後の絵を、開いているプロジェクトのサムネイルとして保存する
        void CaptureProjectThumbnail(EngineSystem* engine)
        {
            GraphicsCore* const graphics = engine ? engine->GetService<GraphicsCore>() : nullptr;
            Render* const render = engine ? engine->GetService<Render>() : nullptr;
            RenderTargetManager* const targets = render ? render->GetRenderTargetManager() : nullptr;
            RenderTarget* const target = targets ? targets->GetPostEffectFinalTarget() : nullptr;
            if (!graphics || !target || !target->GetResource()) {
                return;
            }
            const std::filesystem::path file = Editor::ProjectThumbnails::FilePath(ProjectPaths::ProjectRoot());
            if (!Editor::ProjectThumbnails::Capture(*graphics, target->GetResource(), target->Resource().State(),
                    WinApp::GetReferenceAspect(), file)) {
                Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System,
                    "プロジェクトのサムネイルを保存できませんでした: {}", Logger::GetInstance().PathToUtf8(file));
            }
        }

        /// @brief 名前の並びを編集する欄の決まり
        struct NameListEditorRules
        {
            const std::vector<std::string>& (*names)() = nullptr;                      ///< 今の並び
            bool (*setNames)(std::vector<std::string>, std::string*) = nullptr;       ///< 並びを決めて保存する
            std::size_t maxCount = 0;                                                  ///< 持てる数の上限（0 なら上限なし）
            const char* addLabel = "";                                                 ///< 足すボタンの文字
            const char* newNamePrefix = "";                                            ///< 足した名前の頭（後ろに番号）
        };

        /// @brief 名前の並びの編集中の控え（確定するまで実体へは流さない。途中の空名で弾かれ続けないように）
        struct NameListEditorState
        {
            std::vector<std::string> editing;
            std::string error;
            bool loaded = false;
        };

        /// @brief 名前の並び（先頭は変えられない）を編集し、「適用」で保存する欄
        void DrawNameListEditor(NameListEditorState& state, const NameListEditorRules& rules)
        {
            if (!state.loaded) {
                state.editing = rules.names();
                state.loaded = true;
            }
            std::vector<std::string>& editing = state.editing;

            for (std::size_t i = 0; i < editing.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                char buffer[64] = {};
                CopyToBuffer(buffer, editing[i]);

                const bool isFirst = (i == 0);
                ImGui::BeginDisabled(isFirst);
                if (UI::InputText(("#" + std::to_string(i)).c_str(), buffer, sizeof(buffer))) {
                    editing[i] = buffer;
                }
                ImGui::EndDisabled();

                if (!isFirst) {
                    UI::SameLine();
                    if (ImGui::SmallButton("外す")) {
                        editing.erase(editing.begin() + static_cast<std::ptrdiff_t>(i));
                        ImGui::PopID();
                        break;
                    }
                }
                ImGui::PopID();
            }

            if ((rules.maxCount == 0 || editing.size() < rules.maxCount) && ImGui::Button(rules.addLabel)) {
                editing.push_back(rules.newNamePrefix + std::to_string(editing.size()));
            }

            UI::Separator();
            if (ImGui::Button("適用")) {
                if (rules.setNames(editing, &state.error)) {
                    editing = rules.names();
                }
            }
            UI::SameLine();
            if (ImGui::Button("戻す")) {
                editing = rules.names();
                state.error.clear();
            }

            if (!state.error.empty()) {
                ImGui::TextColored(Editor::Theme::kError, "%s", state.error.c_str());
            }
        }

        /// @brief 当たり判定のレイヤーの名前を編集する欄
        /// @details 実体は `Application/Config/EngineSettings/Layers.json`。
        ///          添字 0 は `Default` 固定で、エンジンが名指しするのはこれだけ。
        void DrawCollisionLayerSettings()
        {
            static NameListEditorState state;
            UI::Hint("スクリプトの CollisionLayer と、シーンの当たり判定の表に出る名前です。");
            UI::Hint("名前を変えても、保存済みのシーンは添字で覚えているので組み合わせは崩れません。");
            DrawNameListEditor(state, {
                .names = &CollisionLayers::Names,
                .setNames = &CollisionLayers::SetNames,
                .maxCount = kMaxCollisionLayers,
                .addLabel = "レイヤーを足す",
                .newNamePrefix = "Layer",
            });
            UI::Hint("適用してもスクリプトの CollisionLayer は次の起動から変わります。");
        }

        /// @brief オブジェクトに付けるタグの名前を編集する欄
        /// @details 実体は `Application/Config/EngineSettings/Tags.json`。
        ///          添字 0 は `Untagged` 固定で、エンジンが名指しするのはこれだけ。
        void DrawTagSettings()
        {
            static NameListEditorState state;
            UI::Hint("インスペクタの Tag で選べる名前です。スクリプトの CompareTag・FindObjectsWithTag で使います。");
            UI::Hint("オブジェクトは名前で覚えているので、ここで名前を変えても付けたタグは変わりません。");
            DrawNameListEditor(state, {
                .names = &GameObjectTags::Names,
                .setNames = &GameObjectTags::SetNames,
                .maxCount = 0,
                .addLabel = "タグを足す",
                .newNamePrefix = "Tag",
            });
        }

        /// @brief 起動時に開くシーンを選ぶ欄
        /// @details 実体は `Application/Config/EngineSettings/Project.json`。
        ///          選んだ時点で書き出すので、ここに保存ボタンは無い。
        void DrawStartupSettings()
        {
            ProjectSettings& settings = ProjectSettings::Get();
            const std::vector<std::string> scenes = SceneSaveSystem::ListSavedScenes();
            const std::string& current = settings.GetInitialSceneName();

            UI::Hint("ゲームを起動したときに最初に開くシーンです。エディタは前回開いていたシーンから始めます。");

            if (scenes.empty()) {
                ImGui::TextColored(Editor::Theme::kError, "シーンが 1 つもありません");
                return;
            }

            const bool missing = !current.empty()
                && std::find(scenes.begin(), scenes.end(), current) == scenes.end();
            const char* const preview = current.empty() ? "（未設定）" : current.c_str();

            if (ImGui::BeginCombo("起動シーン", preview)) {
                for (const std::string& name : scenes) {
                    if (ImGui::Selectable(name.c_str(), name == current)) {
                        settings.SetInitialSceneName(name);
                    }
                }
                ImGui::EndCombo();
            }

            if (current.empty()) {
                UI::Hint("未設定のときは、保存されているシーンの先頭を開きます。");
            } else if (missing) {
                ImGui::TextColored(Editor::Theme::kError,
                    "このシーンが見つかりません。先頭のシーンを開きます");
            }
        }

        /// @brief ローディング画面に敷ける画像（プロジェクトの `Application/Assets` の下）を綴りで集める
        std::vector<std::string> ListSplashImages()
        {
            std::vector<std::string> images;
            std::error_code ec;
            const std::filesystem::path root = ProjectPaths::Resolve("Application/Assets");
            std::filesystem::recursive_directory_iterator it(root, ec);
            for (; !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
                if (!it->is_regular_file(ec)) {
                    continue;
                }
                std::wstring extension = it->path().extension().wstring();
                std::transform(extension.begin(), extension.end(), extension.begin(),
                    [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
                if (extension != L".png" && extension != L".jpg" && extension != L".jpeg" && extension != L".bmp") {
                    continue;
                }
                const std::u8string relative = ProjectPaths::MakeRelative(it->path()).generic_u8string();
                if (!relative.empty()) {
                    images.emplace_back(relative.begin(), relative.end());
                }
            }
            std::sort(images.begin(), images.end());
            return images;
        }

        /// @brief 設定の文字列を編集する欄の状態（編集中は入力中の文字を保つ）
        struct SettingTextField
        {
            std::string buffer;
            bool editing = false;
        };

        /// @brief 設定の文字列を編集する欄を出す
        /// @return 入力を終えて中身が変わったら true（呼び出し側が buffer を保存する）
        bool DrawSettingText(const char* label, const char* hint, const std::string& current,
            SettingTextField& field, bool multiline)
        {
            if (!field.editing) {
                field.buffer = current;
            }
            if (multiline) {
                UI::InputStringMultiline(label, field.buffer, ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 4.5f));
            } else {
                UI::InputStringWithHint(label, hint, field.buffer);
            }
            field.editing = ImGui::IsItemActive();
            return ImGui::IsItemDeactivatedAfterEdit();
        }

        /// @brief 書き出したゲームのローディング画面に出す文字（題名・小見出し・ヒント）の欄
        /// @details ヒントは 1 行に 1 つ書き、起動のたびにその中から 1 つ出る
        void DrawGameSplashSettings()
        {
            static SettingTextField title;
            static SettingTextField subtitle;
            static SettingTextField tips;

            ProjectSettings& settings = ProjectSettings::Get();
            ImGui::SeparatorText("書き出したゲームの画面");

            const std::string projectName = settings.GetProjectName();
            if (DrawSettingText("題名", projectName.c_str(), settings.GetSplashTitle(), title, false)) {
                settings.SetSplashTitle(title.buffer);
            }
            if (DrawSettingText("小見出し", "（出さない）", settings.GetSplashSubtitle(), subtitle, false)) {
                settings.SetSplashSubtitle(subtitle.buffer);
            }

            std::string joined;
            for (const std::string& tip : settings.GetSplashTips()) {
                joined += joined.empty() ? tip : "\n" + tip;
            }
            if (DrawSettingText("ヒント", "", joined, tips, true)) {
                std::vector<std::string> lines;
                size_t begin = 0;
                while (begin <= tips.buffer.size()) {
                    const size_t end = (std::min)(tips.buffer.find('\n', begin), tips.buffer.size());
                    std::string line = tips.buffer.substr(begin, end - begin);
                    if (!line.empty() && line.back() == '\r') {
                        line.pop_back();
                    }
                    if (!line.empty()) {
                        lines.push_back(std::move(line));
                    }
                    begin = end + 1;
                }
                settings.SetSplashTips(std::move(lines));
            }
            UI::Hint("題名を空にするとプロジェクト名を出します。ヒントは 1 行に 1 つ書くと、起動のたびにどれか 1 つが出ます。");

            const SplashScreen::Font& currentFont = SplashScreen::ResolveFont();
            if (ImGui::BeginCombo("字体", currentFont.label)) {
                for (const SplashScreen::Font& font : SplashScreen::GetFonts()) {
                    if (ImGui::Selectable(font.label, &font == &currentFont)) {
                        settings.SetSplashFont(font.id);
                    }
                }
                ImGui::EndCombo();
            }
            UI::Hint("題名・小見出し・段階の名前・ヒントの字です。選んだ字体のファイルだけが書き出したゲームに入ります"
                     "（Zen Kaku Gothic New は約 4.6MB、Noto Sans JP は約 9.6MB、しっぽり明朝 B1 は約 30MB）。"
                     "Michroma は英字だけの題名と割合に使い、日本語は Zen Kaku Gothic New で描きます。");
        }

        /// @brief ローディング画面を今の設定で数秒だけ出す（見本のステップを順に進める。そのあいだエディタは止まる）
        /// @param firstRun 初回の起動の表示（警告あり・前回の時間なし）で出すなら true
        void PreviewSplash(SplashScreen::Style style, bool firstRun)
        {
            /// @brief 見本のステップ（detail が "count" なら本数、"file" なら画像の名前を細目に出す）
            struct PreviewStep {
                StartupPhase phase;
                const char* label;
                double seconds;
                const char* detail;
            };
            static constexpr PreviewStep kSteps[] = {
                { StartupPhase::Prepare, "基盤: COM / ログ / アセットデータベース", 0.20, nullptr },
                { StartupPhase::Prepare, "フレームレート制御", 0.03, nullptr },
                { StartupPhase::Prepare, "オーディオ（非同期開始）", 0.03, nullptr },
                { StartupPhase::Device, "DirectX12 デバイス", 0.40, nullptr },
                { StartupPhase::Device, "テクスチャ管理 / モデル管理", 0.05, nullptr },
                { StartupPhase::Shader, "シェーダ事前コンパイル（並列）", 0.60, "count" },
                { StartupPhase::Asset, "モデル先読み開始", 0.03, nullptr },
                { StartupPhase::Renderer, "シェーダープログラムキャッシュ", 0.05, nullptr },
                { StartupPhase::Renderer, "レンダードメイン（GBuffer / シャドウ / RT）", 0.35, nullptr },
                { StartupPhase::Renderer, "レンダラー: モデル / スキンモデル", 0.10, nullptr },
                { StartupPhase::Renderer, "ポストエフェクト", 0.25, nullptr },
                { StartupPhase::System, "入力", 0.05, nullptr },
                { StartupPhase::System, "サブシステム: ScriptSubsystem", 0.20, nullptr },
                { StartupPhase::System, "レンダーパイプライン構築", 0.05, nullptr },
                { StartupPhase::Scene, "シーン管理システム", 0.03, nullptr },
                { StartupPhase::Scene, "シーン構築", 0.80, "file" },
                { StartupPhase::Scene, "デバッグUI 接続", 0.03, nullptr },
            };
            constexpr double kFirstRunScale = 2.5;
            constexpr DWORD kHoldMs = 800;

            std::vector<SplashScreen::Step> steps;
            for (const PreviewStep& step : kSteps) {
                steps.push_back(SplashScreen::Step{ step.label, step.phase, firstRun ? 0.0 : step.seconds });
            }

            SplashScreen splash;
            splash.Show(::GetModuleHandleW(nullptr), style);
            splash.SetSteps(std::move(steps), firstRun);
            for (size_t i = 0; i < std::size(kSteps); ++i) {
                const PreviewStep& step = kSteps[i];
                const double seconds = (firstRun && step.detail) ? step.seconds * kFirstRunScale : step.seconds;
                splash.BeginStep(i);
                const auto start = std::chrono::steady_clock::now();
                for (;;) {
                    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
                    if (elapsed >= seconds) {
                        splash.EndStep(i, elapsed);
                        break;
                    }
                    if (step.detail) {
                        const auto done = static_cast<int32_t>(elapsed / seconds * 140.0);
                        splash.SetDetail(std::string_view(step.detail) == "count"
                            ? std::format("事前コンパイル {} / 140 本", done)
                            : std::format("画像 sample_{:02}.png", done % 48));
                    }
                    ::Sleep(16);
                }
            }
            splash.Finish();
            ::Sleep(kHoldMs);
            splash.Close();
        }

        void DrawLoadingScreenSettings();

        /// @brief 起動時のローディング画面に敷く画像を選ぶ欄
        /// @details 実体は `Application/Config/EngineSettings/Project.json` の `splashImage`。
        ///          候補の一覧は選択肢を開いたときに集め直す。
        void DrawSplashSettings()
        {
            constexpr const char* kDefaultLabel = "エンジンの既定（沖縄ビーチ）";
            static std::vector<std::string> candidates;
            static bool listed = false;

            ProjectSettings& settings = ProjectSettings::Get();
            const std::string current = settings.GetSplashImage();

            ImGui::Spacing();
            if (ImGui::BeginCombo("ローディング画面の画像", current.empty() ? kDefaultLabel : current.c_str())) {
                if (!listed) {
                    candidates = ListSplashImages();
                    listed = true;
                }
                if (ImGui::Selectable(kDefaultLabel, current.empty())) {
                    settings.SetSplashImage({});
                }
                for (const std::string& image : candidates) {
                    if (ImGui::Selectable(image.c_str(), image == current)) {
                        settings.SetSplashImage(image);
                    }
                }
                ImGui::EndCombo();
            } else {
                listed = false;
            }

            UI::Hint("起動中に出す画面の背景です。次の起動から使われ、書き出したゲームにも入ります。"
                     "16:9 の画像（1920 × 1080 など）がちょうど収まり、ほかの比率は中央を切り抜きます。");

            std::error_code ec;
            if (!current.empty() && !std::filesystem::is_regular_file(ProjectPaths::Resolve(current), ec)) {
                ImGui::TextColored(Editor::Theme::kError, "この画像が見つかりません。エンジンの既定の画像を使います");
            }

            DrawGameSplashSettings();

            static bool previewFirstRun = false;
            ImGui::Spacing();
            if (ImGui::Button("エディタの画面を試す")) {
                PreviewSplash(SplashScreen::Style::Editor, previewFirstRun);
            }
            ImGui::SameLine();
            if (ImGui::Button("ゲームの画面を試す")) {
                PreviewSplash(SplashScreen::Style::Game, previewFirstRun);
            }
            ImGui::SameLine();
            ImGui::Checkbox("初回の起動として出す", &previewFirstRun);
            UI::Hint("押すと今の設定のローディング画面を見本のステップで数秒出します（そのあいだエディタは止まります）。"
                     "「初回の起動として出す」に印を付けると、初回の警告が出て残り時間は出ません。");

            DrawLoadingScreenSettings();
        }

        /// @brief シーンを切り替えるときのロード画面を、プロジェクトのシェーダで描く設定の欄
        /// @details 画像は 1 行に 1 つ書き、並び順にシェーダの gImage0〜gImage7 へ入る
        void DrawLoadingScreenSettings()
        {
            static SettingTextField shader;
            static SettingTextField images;

            ProjectSettings& settings = ProjectSettings::Get();
            ImGui::SeparatorText("シーンを切り替えるときのロード画面");

            if (DrawSettingText("シェーダ", "（エンジンの既定のロード画面）", settings.GetLoadingScreenShader(), shader, false)) {
                settings.SetLoadingScreenShader(shader.buffer);
            }

            std::string joined;
            for (const std::string& image : settings.GetLoadingScreenImages()) {
                joined += joined.empty() ? image : "\n" + image;
            }
            if (DrawSettingText("画像", "", joined, images, true)) {
                std::vector<std::string> lines;
                size_t begin = 0;
                while (begin <= images.buffer.size()) {
                    const size_t end = (std::min)(images.buffer.find('\n', begin), images.buffer.size());
                    std::string line = images.buffer.substr(begin, end - begin);
                    if (!line.empty() && line.back() == '\r') {
                        line.pop_back();
                    }
                    if (!line.empty()) {
                        lines.push_back(std::move(line));
                    }
                    begin = end + 1;
                }
                settings.SetLoadingScreenImages(std::move(lines));
            }
            UI::Hint("コンピュートシェーダ（Application/Assets/… の .hlsl）でロード画面を描きます。"
                     "画像は 1 行に 1 つ書くと、並び順にシェーダの gImage0〜gImage7 へ入ります。"
                     "次の起動から使われます。シェーダを作れないときはエンジンの既定のロード画面になります。");

            std::error_code ec;
            const std::string& path = settings.GetLoadingScreenShader();
            if (!path.empty() && !std::filesystem::is_regular_file(ProjectPaths::Resolve(path), ec)) {
                ImGui::TextColored(Editor::Theme::kError, "このシェーダが見つかりません。エンジンの既定のロード画面を使います");
            }
        }
    }

    DebugSubsystem::DebugSubsystem()
        : imGui_(std::make_unique<ImGuiManager>())
        , gameDebugUI_(std::make_unique<GameDebugUI>())
    {
    }

    DebugSubsystem::~DebugSubsystem() = default;

    void DebugSubsystem::Initialize(EngineSystem* engine, [[maybe_unused]] const EngineConfig& config)
    {
        engine_ = engine;

        auto* dx = engine_->GetService<GraphicsCore>();

        // ImGuiマネージャークラスの初期化
        imGui_->Initialize(engine_->GetWinApp()->GetHwnd(), dx);

        // Canvas プレビュー ビューポートの初期化（背景テクスチャ読み込み）
        if (auto* canvasViewport = imGui_->GetCanvasViewport()) {
            canvasViewport->Initialize(engine_);
        }

        // GPU タイムスタンププロファイラーの初期化
        gpuProfiler_.Initialize(dx->GetDevice());

        // インスペクタにエンジンの型の出し方を登録する
        Editor::ComponentInspectors::RegisterEngineTypes();

        // ゲームデバッグUIの初期化（DockingUIを渡す）
        gameDebugUI_->Initialize(engine_, imGui_->GetDockingUI());

        // Undo / Redo が今のシーンを引けるようにし、再生の前にシーンを控え、停止したら控えから組み直す
        Editor::SceneAccess::Bind(engine_);
        Editor::SceneAccess::KeepLayoutChangesInUndo(true);
        playModeController_ = std::make_unique<Editor::PlayModeController>();
        playModeController_->Initialize(engine_, gameDebugUI_.get());
        gameDebugUI_->SetPlayModeController(playModeController_.get());

        // シーンビューへ重ねる線を、シーンの深度と比べて描けるようにする
        RenderDomainContext* const renderDomain = engine_->GetRenderDomainContext();
        Editor::SceneOverlayOcclusion::Get().Initialize(*dx, renderDomain ? renderDomain->GetSceneDepth() : nullptr);

        // シーンビューにライトのアイコンと、選んだライトの届く範囲を描く
        lightGizmos_ = std::make_unique<Editor::SceneLightGizmos>();
        lightGizmos_->Initialize(*dx);

        // シーンビューに局所の霧の形の輪郭を描く
        fogVolumeGizmos_ = std::make_unique<Editor::SceneFogVolumeGizmos>();
        fogVolumeGizmos_->Initialize();

        // シーンビューに、選んだデカールの箱と映す向きを描く
        decalGizmos_ = std::make_unique<Editor::SceneDecalGizmos>();
        decalGizmos_->Initialize();

        // シーンビューに、選んだ「水たまりの範囲」の箱を描く
        rainGizmos_ = std::make_unique<Editor::SceneRainGizmos>();
        rainGizmos_->Initialize();

        // シーンビューで選んでいる物の縁を線で囲む
        selectionOutline_ = std::make_unique<Editor::SceneSelectionOutline>();
        selectionOutline_->Initialize(*dx);

        // LoggerからConsoleUIへのログ転送を接続
        if (auto* console = GetConsole()) {
            Logger::GetInstance().SetConsoleCallback(
                [console](LogLevel level, const std::string& category, const std::string& message) {
                    ConsoleLogLevel consoleLevel = ConsoleLogLevel::Info;
                    switch (level) {
                    case LogLevel::Debug:
                    case LogLevel::Trace:
                        consoleLevel = ConsoleLogLevel::Debug;
                        break;
                    case LogLevel::Info:
                        consoleLevel = ConsoleLogLevel::Info;
                        break;
                    case LogLevel::Warn:
                        consoleLevel = ConsoleLogLevel::Warning;
                        break;
                    case LogLevel::Error:
                    case LogLevel::Critical:
                        consoleLevel = ConsoleLogLevel::Error;
                        break;
                    }
                    console->AddLog(message, consoleLevel, category);
                });
        }

        // CPU・GPU・スクリプトの時間をまとめたプロファイラ（下段で Console と並べる）
        spikeRecorder_.Initialize(engine_, &gpuProfiler_);
        profilePlots_.Initialize(engine_);
        profilerPanel_ = std::make_unique<ProfilerPanel>();
        profilerPanel_->Initialize(engine_, &gpuProfiler_, &spikeRecorder_);
        AddPanel({
            .id = "Profiler",
            .placement = Editor::PanelPlacement::Window,
            .group = Editor::PanelGroup::Analysis,
            .defaultDock = Editor::DockArea::Bottom,
            .defaultVisible = true,
            .defaultWidth = 900.0f,
            .defaultHeight = 360.0f,
            .draw = [this]() { profilerPanel_->Draw(); },
            });

        // キーコンフィグUIの登録
        AddPanel({
            .id = "Key Config",
            .placement = Editor::PanelPlacement::Window,
            .group = Editor::PanelGroup::Editor,
            .draw = [this]() {
                if (auto* inputManager = engine_->GetService<InputManager>()) {
                    keyConfigUI_.Draw(inputManager->GetQuery());
                }
            },
            });

        // エンジン統計ウィンドウ（EngineDebug メニュー：カテゴリ別個別ウィンドウ）
        engineStatsWindow_ = std::make_unique<EngineStatsWindow>();
        engineStatsWindow_->SetEngineSystem(engine_);
        engineStatsWindow_->SetGpuProfiler(&gpuProfiler_);
        if (auto* mm = engine_->GetService<ModelManager>()) {
            engineStatsWindow_->SetModelManager(mm);
        }

        // Collect() はフレームごとに1回だけ呼ぶ（描画後に DrawImGuiWithProfiling 直前で実行）
        // 統計は Inspector のタブとして出す（Window > Analysis > Engine Stats で開閉）
        const auto addStatsTab = [this](const char* id, void (EngineStatsWindow::*tab)()) {
            AddPanel({
                .id = id,
                .placement = Editor::PanelPlacement::InspectorTab,
                .group = Editor::PanelGroup::Analysis,
                .draw = [this, tab]() { (engineStatsWindow_.get()->*tab)(); },
                });
            };
        addStatsTab("パフォーマンス", &EngineStatsWindow::DrawPerformanceTab);
        addStatsTab("レンダリング", &EngineStatsWindow::DrawRenderingTab);
        addStatsTab("シーン", &EngineStatsWindow::DrawSceneTab);
        addStatsTab("リソース", &EngineStatsWindow::DrawResourceTab);
        addStatsTab("メモリ", &EngineStatsWindow::DrawMemoryTab);

        // ── ドメイン固有パネルの登録 ──

        // 大気散乱・雲は全シーン既定の機能のため、シーン所有の facade ではなく
        // エンジン寿命で常時登録する（どのシーンでもインスペクタから編集できる）
        atmosphereEditor_ = std::make_unique<AtmosphereEditor>();
        atmosphereEditor_->Initialize(*engine_);
        cloudEditor_ = std::make_unique<VolumetricCloudEditor>();
        cloudEditor_->Initialize(*engine_);
        fogEditor_ = std::make_unique<FogEditor>();
        fogEditor_->Initialize(*engine_);
        ddgiEditor_ = std::make_unique<DDGIEditor>();
        ddgiEditor_->Initialize(*engine_);
        rtReflectionEditor_ = std::make_unique<RTReflectionEditor>();
        rtReflectionEditor_->Initialize(*engine_);
        rainEditor_ = std::make_unique<RainEditor>();
        rainEditor_->Initialize();

        // エディタ設定の自動保存セクション（登録時に保存済み JSON から前回状態が復元される）。
        // CVar が増えてもここへの追記は不要（レジストリを走査するため）。
        // プロジェクト設定（r./sys. → Config/EngineSettings/CVars.json）と
        // 個人の作業状態（d. → Saved/EditorSettings/EditorState.json）の 2 セクションに分ける
        if (auto* editorSettings = engine_->GetSubsystem<EditorSettingsSubsystem>()) {
            // 旧形式（Saved/EditorSettings/CVars.json 全部入り）があれば先に 2 層へ移行する
            CVarSettingsSection::MigrateLegacyFile();
            // 古い版のプロジェクト設定にある水の性質と風を、各シーンへ移す
            WaterSettingsMigration::MigrateProject();

            cvarConfigSection_ = std::make_unique<CVarSettingsSection>(/*userStatePart=*/false);
            editorSettings->RegisterSection(cvarConfigSection_.get(), this);
            cvarStateSection_ = std::make_unique<CVarSettingsSection>(/*userStatePart=*/true);
            editorSettings->RegisterSection(cvarStateSection_.get(), this);

            // エディタ視点カメラの設定・姿勢（シーンの生成より前に読み込む）
            sceneCameraSection_ = std::make_unique<Editor::SceneCameraSection>();
            editorSettings->RegisterSection(sceneCameraSection_.get(), this);

            // パネルの開閉。ここより後に登録されるパネルにも復元値が効く
            panelStateSection_ = std::make_unique<Editor::EditorPanelStateSection>();
            editorSettings->RegisterSection(panelStateSection_.get(), this);

            // 画面の配置（ドックとウィンドウの位置・常設ウィンドウの開閉・Project のフォルダ）
            if (DockingUI* const docking = imGui_->GetDockingUI()) {
                layoutSection_ = std::make_unique<Editor::EditorLayoutSection>(
                    *gameDebugUI_, *docking, imGui_->GetProjectView());
                editorSettings->RegisterSection(layoutSection_.get(), this);
            }
        }

        // 静的初期化中（main より前）に溜まった CVar の警告をログへ流す。
        // 登録数もここで出るので、想定より少なければ定義漏れに気づける
        CVarRegistry::Get().FlushPendingWarnings();

        // 保存値で既定値から上書きされている CVar の一覧（両セクションの復元後に 1 回）
        CVarSettingsSection::LogOverriddenCVars();

        // 全 CVar の一覧・検索パネル（機能別パネルとは別に、横断的に触るための入口）
        // Engine Settings ウィンドウの「Editor Settings」管理パネル
        // （自動保存セクションの一覧・最終保存時刻・リセット / バックアップ復元）
        AddPanel({
            .id = "Editor Settings",
            .placement = Editor::PanelPlacement::SettingsSection,
            .group = Editor::PanelGroup::Editor,
            .draw = [this]() {
                EditorSettingsPanel::Draw(
                    engine_ ? engine_->GetSubsystem<EditorSettingsSubsystem>() : nullptr);
            },
            });

        // 起動時に開くシーン（CVar で表せない文字列なので Project.json が持つ）
        AddPanel({
            .id = "Startup",
            .placement = Editor::PanelPlacement::SettingsSection,
            .group = Editor::PanelGroup::General,
            .draw = [] {
                DrawStartupSettings();
                DrawSplashSettings();
            },
            });

        // 当たり判定のレイヤーの名前（CVar で表せないのでプロジェクト設定が持つ）
        AddPanel({
            .id = "Collision Layers",
            .placement = Editor::PanelPlacement::SettingsSection,
            .group = Editor::PanelGroup::General,
            .draw = [] { DrawCollisionLayerSettings(); },
            });

        // オブジェクトに付けるタグの名前
        AddPanel({
            .id = "Tags",
            .placement = Editor::PanelPlacement::SettingsSection,
            .group = Editor::PanelGroup::General,
            .draw = [] { DrawTagSettings(); },
            });

        // ポストエフェクトはシーンが持つ見た目なので、シーンに置いた
        // PostProcess コンポーネントのインスペクタとして出す（Engine Settings には出さない）
        registrations_.push_back(Editor::ComponentInspectors::Register("PostProcess", {
            .displayName = "ポストエフェクト",
            .drawBody = [this](IComponent&) {
                if (auto* postEffect = engine_->GetService<PostEffectManager>()) {
                    postEffect->DrawImGuiContent();
                }
                return false;
            },
            }));

        // Rendering Techniques パネル（SSAO, TAA等のレンダリング技術）
        AddPanel({
            .id = "Rendering Techniques",
            .placement = Editor::PanelPlacement::SettingsSection,
            .group = Editor::PanelGroup::Rendering,
            .draw = [this]() {
                if (auto* renderingTechniqueManager = engine_->GetService<RenderingTechniqueManager>()) {
                    renderingTechniqueManager->DrawImGui();
                }
            },
            });

        // 小さく描いて画面の大きさに戻す設定
        AddPanel({
            .id = "Upscaling",
            .placement = Editor::PanelPlacement::SettingsSection,
            .group = Editor::PanelGroup::Rendering,
            .draw = [this] { UpscalingPanel::Draw(engine_->GetService<GraphicsCore>()); },
            });

        // 開いているシーンの設定（足した Feature・既定の床・衝突マトリクス）
        AddPanel({
            .id = "Scene Settings",
            .placement = Editor::PanelPlacement::SettingsSection,
            .draw = [this] { SceneSettingsPanel::Draw(*engine_); },
            });

        // Render Pass デバッグパネル（各パスの中間バッファを可視化）
        {
            auto* renderDx = engine_->GetService<GraphicsCore>();
            auto* renderComp = engine_->GetService<Render>();
            renderPassDebugPanel_.Initialize(renderDx);
            renderPassDebugPanel_.SetRenderDomainContext(engine_->GetRenderDomainContext());
            if (renderComp) {
                renderPassDebugPanel_.SetRenderTargetManager(renderComp->GetRenderTargetManager());
            }
            AddPanel({
                .id = "Render Pass",
                .placement = Editor::PanelPlacement::Window,
                .group = Editor::PanelGroup::Rendering,
                .draw = [this]() { renderPassDebugPanel_.Draw(); },
                });
        }

        // ゲーム映像だけを映す専用ウィンドウ（ImGui を経由しない自前の HWND＋スワップチェーン）
        gameOutputWindow_.Initialize(dx, engine_->GetService<PostEffectManager>(),
            engine_->GetWinApp() ? engine_->GetWinApp()->GetHwnd() : nullptr);

        // プロファイラーが頼んだときだけ、ゲームの画面の小さな写真を Tracy へ送る
        frameImageCapture_.Initialize(dx, engine_->GetService<PostEffectManager>());

        // RenderGraph ノードエディタ（imnodes）。
        // パスの依存・実行順・GPU 時間・バリアを 1 枚のグラフとして見せ、
        // ノードから直接パスの有効/無効を切り替えられるようにする。
        renderGraphEditorPanel_.Initialize(engine_, &gpuProfiler_);
        AddPanel({
            .id = "Render Graph",
            .placement = Editor::PanelPlacement::Window,
            .group = Editor::PanelGroup::Rendering,
            .draw = [this]() { renderGraphEditorPanel_.Draw(); },
            });

        // シェーダーグラフの窓（Project で .shadergraph を開くと出る）
        Editor::ShaderGraph::ShaderGraphEditor::Get().Initialize(engine_);
        AddPanel({
            .id = Editor::ShaderGraph::ShaderGraphEditor::kPanelId,
            .placement = Editor::PanelPlacement::Window,
            .group = Editor::PanelGroup::Rendering,
            .defaultWidth = 1180.0f,
            .defaultHeight = 720.0f,
            .draw = []() { Editor::ShaderGraph::ShaderGraphEditor::Get().Draw(); },
            });

        // アニメーター設定の窓（Project で .animator を開くと出る）
        Editor::AnimatorEditor::Get().Initialize(engine_);
        AddPanel({
            .id = Editor::AnimatorEditor::kPanelId,
            .placement = Editor::PanelPlacement::Window,
            .group = Editor::PanelGroup::General,
            .defaultWidth = 1280.0f,
            .defaultHeight = 720.0f,
            .draw = []() { Editor::AnimatorEditor::Get().Draw(); },
            });

        // VFX エディタの窓（Project で .vfx を開くと出る）
        Editor::VfxEditor::Get().Initialize(engine_);
        AddPanel({
            .id = Editor::VfxEditor::kPanelId,
            .placement = Editor::PanelPlacement::Window,
            .group = Editor::PanelGroup::Rendering,
            .defaultDock = Editor::DockArea::Bottom,
            .defaultWidth = 1320.0f,
            .defaultHeight = 640.0f,
            .draw = []() { Editor::VfxEditor::Get().Draw(); },
            });

        // レイトレーシングのデバッグ窓（Debug メニュー > Ray Tracing）
        // 概要・中間結果・見え方・レイの追跡・加速構造・チェックの 6 つのタブ
        rayTracingDebugPanel_.Initialize(engine_, &gpuProfiler_);
        AddPanel({
            .id = "Ray Tracing",
            .placement = Editor::PanelPlacement::Window,
            .group = Editor::PanelGroup::Rendering,
            .defaultWidth = 780.0f,
            .defaultHeight = 720.0f,
            .draw = [this]() { rayTracingDebugPanel_.Draw(); },
            });

        // イベントバスのデバッグパネル（Debug メニュー > Event Bus）
        // 疎結合にすると「誰が誰に反応したか」がコードから読めなくなるので、
        // 型ごとの購読者数・発行回数と直近に流れたイベントを常に見えるようにしておく。
        AddPanel({
            .id = "Event Bus",
            .placement = Editor::PanelPlacement::Window,
            .group = Editor::PanelGroup::Analysis,
            .defaultWidth = 620.0f,
            .defaultHeight = 620.0f,
            .draw = []() { EventBus::GetInstance().DrawImGui(); },
            });

        // トゥイーンのデバッグパネル（Debug メニュー > Tween）
        // 再生中の本数・進捗・link 先を並べる。link 無しの行は警告色にしてある
        // （対象が破棄されたときに解放済みメモリを踏む唯一の経路がそれのため）。
        AddPanel({
            .id = "Tween",
            .placement = Editor::PanelPlacement::Window,
            .group = Editor::PanelGroup::Analysis,
            .defaultWidth = 620.0f,
            .defaultHeight = 620.0f,
            .draw = []() { TweenManager::GetInstance().DrawImGui(); },
            });

        // その他の固定ウィンドウをドッキングシステムに登録
        DockingUI* dockingUI = imGui_->GetDockingUI();
        if (dockingUI) {
            // GameViewportが作成するウィンドウを中央に配置
            dockingUI->RegisterWindow("Game", Editor::DockArea::Center);

            // Canvasプレビューウィンドウを Game と同じ位置にタブとして配置
            dockingUI->RegisterWindow("Canvas", Editor::DockArea::Center);
        }

    }

    void DebugSubsystem::AddPanel(Editor::EditorPanelDesc desc)
    {
        registrations_.push_back(Editor::EditorPanelRegistry::Get().Register(std::move(desc)));
    }

    void DebugSubsystem::PlotThreadPools() const
    {
#if CORE_TRACY_ENABLED
        if (!CORE_PROFILE_IS_CONNECTED()) {
            return;
        }
        if (const ThreadPool* const pool = TextureManager::GetInstance().GetThreadPool()) {
            const ThreadPool::Stats stats = pool->GetStats();
            CORE_PROFILE_PLOT("TextureLoader: 待ち", static_cast<int64_t>(stats.pendingTasks));
            CORE_PROFILE_PLOT("TextureLoader: 実行中", static_cast<int64_t>(stats.activeTasks));
        }
        const ModelManager* const models = engine_ ? engine_->GetService<ModelManager>() : nullptr;
        if (const ThreadPool* const pool = models ? models->GetThreadPool() : nullptr) {
            const ThreadPool::Stats stats = pool->GetStats();
            CORE_PROFILE_PLOT("ModelLoader: 待ち", static_cast<int64_t>(stats.pendingTasks));
            CORE_PROFILE_PLOT("ModelLoader: 実行中", static_cast<int64_t>(stats.activeTasks));
        }
#endif
    }

    void DebugSubsystem::Finalize()
    {
        // 閉じる前のゲーム画面を、プロジェクトのサムネイルとして撮っておく
        CaptureProjectThumbnail(engine_);

        // エディタ設定セクションの解除（解除時に最終保存が走る）。
        // EngineSystem::Finalize は登録の逆順で呼ぶため、この時点で
        // EditorSettingsSubsystem はまだ Finalize されていない
        if (engine_) {
            if (auto* editorSettings = engine_->GetSubsystem<EditorSettingsSubsystem>()) {
                editorSettings->UnregisterSections(this);
            }
        }
        cvarConfigSection_.reset();
        cvarStateSection_.reset();
        panelStateSection_.reset();
        layoutSection_.reset();

        // 再生の開始と停止に差し込んだ処理を外す
        if (playModeController_) {
            playModeController_->Finalize();
        }
        if (gameDebugUI_) {
            gameDebugUI_->SetPlayModeController(nullptr);
        }
        Editor::SceneAccess::KeepLayoutChangesInUndo(false);
        Editor::SceneAccess::Bind(nullptr);

        // コンソールUIへのログ転送を解除（ImGui解放前に行う）
        Logger::GetInstance().ClearConsoleCallback();

        // ゲーム映像専用ウィンドウ（GPU 待ちを含むので ImGui / プロファイラより先に畳む）
        gameOutputWindow_.Finalize();
        frameImageCapture_.Finalize();
        profilePlots_.Finalize();

        // RenderGraph エディタの終了処理（imnodes コンテキストは ImGui より先に解放する）。
        // パスの有効状態を上書きしたまま終わらないよう、ここで元へ戻す。
        renderGraphEditorPanel_.Finalize();

        // シェーダーグラフの窓の終了処理（imnodes の状態は ImGui より先に解放する）
        Editor::ShaderGraph::ShaderGraphEditor::Get().Finalize();

        // アニメーター設定の窓の終了処理（開いている設定の Undo の履歴を外す）
        Editor::AnimatorEditor::Get().Finalize();
        Editor::VfxEditor::Get().Finalize();

        // レイトレーシングのデバッグ窓の線とゲーム画面へ重ねる口を外し、切り分けのスイッチを戻す
        rayTracingDebugPanel_.Finalize();

        // シーンビューのライトのアイコンと、深度と比べて描く PSO（GPU より先に放す）
        lightGizmos_.reset();
        fogVolumeGizmos_.reset();
        selectionOutline_.reset();
        Editor::SceneOverlayOcclusion::Get().Finalize();

        // プロファイラーの終了処理（ImGui より先に解放）
        gpuProfiler_.Finalize();

        // ImGuiの終了処理
        if (imGui_) {
            imGui_->Finalize();
        }
    }

    void DebugSubsystem::BeginFrame()
    {
        if (!engine_) {
            return;
        }

        // フレーム開始時にレンダリング統計をリセット
        EngineStats::GetInstance().BeginFrame();

        // 入力欄へ文字を打っている間は、その文字をゲームへ流さない
        //（インスペクタで名前を打つとキャラが動いてしまう）。
        // WantCaptureKeyboard はウィンドウを選んでいるだけでも立つので、
        // 文字を受け取っているかだけを見る（エディタのカメラ操作を巻き添えにしない）
        if (auto* inputManager = engine_->GetService<InputManager>()) {
            const bool typing = ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput;
            inputManager->GetQuery().SetKeyboardSuppressed(typing);
        }

        // RenderGraph エディタが閉じられていればスナップショット複製を止める
        //（Draw() はウィンドウが開いている間しか呼ばれないため、止める判断はここでしかできない）
        renderGraphEditorPanel_.SyncCaptureState();

        // レイトレーシングのデバッグ窓が閉じられていれば、切り分けのスイッチを戻す
        rayTracingDebugPanel_.BeginFrame();

        // ゲーム映像専用ウィンドウの生成・破棄・リサイズはここで確定させる。
        // GPU 待ちを伴うため、コマンドリストへの記録が始まる前でなければならない。
        if (gameDebugUI_) {
            if (gameOutputWindow_.ConsumeCloseRequest()) {
                gameDebugUI_->SetStandaloneGameWindowVisible(false);
            }
            gameOutputWindow_.RequestVisible(gameDebugUI_->IsStandaloneGameWindowVisible());
        }
        {
            CORE_PROFILE_ZONE("GameOutputWindow Apply");
            gameOutputWindow_.ApplyPendingRequests();
        }

        // 上下のバーが同じ値を出せるよう、描き始める前に状態を集める
        if (gameDebugUI_) {
            CORE_PROFILE_ZONE("RefreshEditorStatus");
            gameDebugUI_->RefreshEditorStatus();
        }

        // ImGuiの開始（PostEffectManagerとGameDebugUIを渡す）
        if (auto* postEffect = engine_->GetService<PostEffectManager>()) {
            CORE_PROFILE_ZONE("ImGuiManager::Begin");
            imGui_->Begin(postEffect, gameDebugUI_.get());
        }

        // F11 でエディタUIを退避している間はメニューバーもパネルも出さない
        //（表示状態の判定は ImGuiManager::Begin がキー入力を処理した後に行うこと）
        if (imGui_->IsEditorUiVisible()) {
            //メニューバーを最初に描画（ドッキングスペースより前）
            {
                CORE_PROFILE_ZONE("ShowMainMenuBar");
                gameDebugUI_->ShowMainMenuBar();
            }

            // その他のデバッグUIの更新（メニューバー以外）
            CORE_PROFILE_ZONE("UpdateDebugPanels");
            gameDebugUI_->UpdateDebugPanels();
        }

        // VFX エディタのプレビューの片付けと、選んでいるエフェクトの停止中の再生
        Editor::VfxEditor::Get().Tick();
    }

    void DebugSubsystem::EndFrame()
    {
        if (imGui_) {
            imGui_->End();
        }
    }

    void DebugSubsystem::BeginRender(RenderContext& context, const FrameContext& frame)
    {
        // RenderGraph 内の各パスが計測できるよう、計測器を文脈へ入れる
        context.gpuProfiler = &gpuProfiler_;

        // 計測のリングスロットを今フレームのスロット番号に合わせ、フレーム全体の計測を始める
        gpuProfiler_.NewFrame(frame.frameIndex);
        gpuProfiler_.BeginCpuTimestamp(GpuTimestampSlot::Total);
        gpuProfiler_.BeginGpuTimestamp(GpuTimestampSlot::Total, frame.cmdList);

        // このコマの枠が前に撮った画面の写真を Tracy へ送る
        frameImageCapture_.SendCompleted(frame.frameIndex);

        // シェーダーグラフの窓が頼んだプレビューを描く
        Editor::ShaderGraph::ShaderGraphEditor::Get().RecordPreview(frame.cmdList);

        // 選んでいる物の縁を描くのに使うカメラの行列とシーンの深度を控える
        if (selectionOutline_) {
            selectionOutline_->BeginFrame(context);
        }
    }

    void DebugSubsystem::EndRender(const FrameContext& frame)
    {
        // 全描画完了後に統計を収集（ドローコール数等が確定した後）
        if (engineStatsWindow_) {
            CORE_PROFILE_ZONE("EngineStatsWindow::Collect");
            engineStatsWindow_->Collect();
        }
        if (profilerPanel_) {
            CORE_PROFILE_ZONE("ProfilerPanel::Collect");
            profilerPanel_->Collect();
        }
        {
            CORE_PROFILE_ZONE("PlotThreadPools");
            PlotThreadPools();
        }
        {
            CORE_PROFILE_ZONE("ProfilePlots");
            profilePlots_.EndRender();
        }

        // Game の窓にだけ、選んでいる物の縁を線で囲んだ絵を出す
        if (selectionOutline_ && imGui_ && imGui_->IsEditorUiVisible()) {
            CORE_PROFILE_ZONE("SelectionOutline");
            GpuProfileZone gpuZone(frame.cmdList, "SelectionOutline");
            const SceneDebugEditor* const sceneEditor = gameDebugUI_ ? gameDebugUI_->GetSceneDebugEditor() : nullptr;
            const GameObject* const selected = sceneEditor ? sceneEditor->GetSelectedObject() : nullptr;
            if (selectionOutline_->Record(frame.cmdList, selected, sceneEditor ? sceneEditor->GetGameObjectManager() : nullptr,
                    imGui_->GetGameViewImageWidth())) {
                imGui_->SetGameViewTexture(selectionOutline_->GetOutputHandle());
            }
        }

        {
            EngineProfileScope scope(engine_, GpuTimestampSlot::ImGuiDraw, frame.cmdList);
            CORE_PROFILE_ZONE("ImGui Draw");
            GpuProfileZone gpuZone(frame.cmdList, "ImGui Draw");
            if (imGui_) {
                // PostEffectPass完了後に最新の finalDisplayHandle_ でGameビューを描画
                auto* dx = engine_->GetService<GraphicsCore>();
                auto* postEffect = engine_->GetService<PostEffectManager>();
                imGui_->DrawGameViewport(dx, postEffect, gameDebugUI_.get());
                imGui_->Draw();
            }
        }

        // ゲーム映像専用ウィンドウへ、ImGui を描いた後の映像を転写するコマンドを積む
        {
            CORE_PROFILE_ZONE("GameOutputWindow Record");
            gameOutputWindow_.RecordDrawCommands();
        }

        // プロファイラーが頼んでいれば、ゲームの画面を縮めて読み戻しへ写す
        frameImageCapture_.Record(frame.cmdList, frame.frameIndex);

        // フレーム全体の計測を閉じ、今フレームの計測結果を読み出し用に解決する
        gpuProfiler_.EndCpuTimestamp(GpuTimestampSlot::Total);
        gpuProfiler_.EndGpuTimestamp(GpuTimestampSlot::Total, frame.cmdList);
        {
            CORE_PROFILE_ZONE("GpuProfiler Resolve");
            gpuProfiler_.ResolveAll(frame.cmdList, frame.frameIndex);
        }
    }

    void DebugSubsystem::AfterPresent()
    {
        // メインの Present が済んだので、ゲーム映像専用ウィンドウを Present する
        {
            CORE_PROFILE_ZONE("GameOutputWindow Present");
            gameOutputWindow_.Present();
        }

        auto* dx = engine_ ? engine_->GetService<GraphicsCore>() : nullptr;
        if (!dx) {
            return;
        }
        // EndFrame でローテーション済みの次フレームスロットを使う
        // （スワップチェーンのインデックスはリサイズで 0 にリセットされるため使わない）
        const UINT nextFrameIndex = dx->Frame().FrameIndex();
        {
            CORE_PROFILE_ZONE("GpuProfiler ReadResults");
            gpuProfiler_.ReadResults(dx->GetCommandQueue(), nextFrameIndex);
        }
        {
            CORE_PROFILE_ZONE("SpikeRecorder::EndFrame");
            spikeRecorder_.EndFrame();
        }

        if (auto* dockingUI = GetDockingUI()) {
            dockingUI->SetTimingData(gpuProfiler_.GetResults());
        }

        // メインウィンドウの Present が済んだこの位置で、外へ出された ImGui ウィンドウを描く。
        // エンジンのコマンドリスト記録中（EndRender など）では呼べない。
        if (imGui_) {
            imGui_->RenderPlatformWindows();
        }
    }

}

#endif // CORE_EDITOR
