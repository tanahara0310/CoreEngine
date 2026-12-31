#include "pch.h"
#include "Framework.h"
#include "Utility/Path/ProjectPaths.h"
#include "Graphics/Render/Pass/RenderPipeline.h"
#include "Graphics/Render/RenderDomainContext.h"
#include "Startup/StartupSequence.h"
#include "Startup/StartupProgress.h"
#include "Startup/SplashScreen.h"
#include "Graphics/Asset/Derived/DerivedData.h"
#include "Utility/Path/CookedPath.h"
#include "Threading/ThreadBudget.h"
#include "Utility/CommandLine/CommandLine.h"
#include "Graphics/Shader/Cache/ShaderCacheStore.h"
#include "Graphics/Shader/Cache/ShaderBlobCache.h"
#include "Graphics/Shader/Cache/ShaderManifest.h"
#include "Utility/Profiler/CpuProfiler.h"
#include "Utility/Profiler/ProfileZone.h"
#include "Diagnostics/EngineStats.h"
#include "EngineSystem/EngineVersion.h"
#include "EngineSystem/Relaunch.h"
#include "EngineSystem/Settings/ProjectSettings.h"
#ifdef CORE_EDITOR
#include "Editor/Launcher/ProjectLauncher.h"
#include "Editor/Launcher/ProjectList.h"
#include "Editor/Project/CacheCleanup.h"
#endif
#include <chrono>
#include <cwchar>
#include <format>


namespace CoreEngine
{
    Framework::~Framework() = default;

    void Framework::BuildStartupTasks(StartupSequence& sequence)
    {
        sequence.Add("ゲーム初期化", [this] { Initialize(); });
    }

    namespace
    {
        /// @brief フォルダが無いか空か
        bool IsMissingOrEmpty(const std::filesystem::path& directory)
        {
            std::error_code ec;
            if (!std::filesystem::is_directory(directory, ec)) {
                return true;
            }
            return std::filesystem::directory_iterator(directory, ec) == std::filesystem::directory_iterator{};
        }

        /// @brief この起動でシェーダのコンパイルや画像・モデルの変換をまとめて行うことになるか
        /// @details クック済みのゲームは変換しない。シェーダのキャッシュが空なら全部コンパイルする。
        ///          変換済みのデータが空でも、前回の起動の記録があれば変換するものが無いプロジェクトとみなす
        bool IsFirstRun(const StartupSequence& sequence)
        {
            if (CookedPath::IsCookedBuild()) {
                return false;
            }
            if (IsMissingOrEmpty(ProjectPaths::EngineIntermediate("ShaderCache"))) {
                return true;
            }
            return IsMissingOrEmpty(ProjectPaths::Intermediate("DerivedData")) && !sequence.HasEstimates();
        }

        /// @brief ローディング画面に並べるステップの一覧を作る
        std::vector<SplashScreen::Step> MakeSplashSteps(const StartupSequence& sequence)
        {
            std::vector<SplashScreen::Step> steps;
            steps.reserve(sequence.GetTotalCount());
            for (size_t i = 0; i < sequence.GetTotalCount(); ++i) {
                steps.push_back(SplashScreen::Step{ sequence.GetStepLabel(i), sequence.GetStepPhase(i), sequence.GetEstimate(i) });
            }
            return steps;
        }

        // ゲームの絵を何コマ描いてから、覆っている黒を透かし始めるか
        constexpr int kFramesUnderSplash = 3;
    }

    void Framework::RunStartupSequence(StartupSequence& sequence, SplashScreen& splash)
    {
        // メインウィンドウはまだ非表示。ローディング画面は別のスレッドが描き続ける
        // エディタは起動ログ、書き出したゲームはエンジンのロゴとメーターの画面を出す
#ifdef CORE_EDITOR
        constexpr SplashScreen::Style kSplashStyle = SplashScreen::Style::Editor;
#else
        constexpr SplashScreen::Style kSplashStyle = SplashScreen::Style::Game;
#endif
        splash.Show(winApp_->GetInstance(), kSplashStyle, winApp_->GetHwnd());

        // 前回の各ステップの時間で進み具合と残り時間を出す（記録が無ければステップの数で割る）
        const std::filesystem::path timingsPath = ProjectPaths::Intermediate("StartupTimings.txt");
        sequence.LoadTimings(timingsPath);
        splash.SetSteps(MakeSplashSteps(sequence), IsFirstRun(sequence));

        // 1 ステップが長い処理（シェーダのコンパイルなど）の内側から、細目と進み具合を画面へ渡す。
        // sink はローカルの splash を参照で掴むので、例外が飛んでも splash より先に必ず外す。
        struct SinkGuard {
            ~SinkGuard() { StartupProgress::ClearSink(); }
        } sinkGuard;

        StartupProgress::SetSink([&splash, &sequence](const char* detail) {
            if (detail) {
                splash.SetDetail(detail);
            }
            splash.SetStepProgress(sequence.GetCurrentStepProgress());
            });

        size_t shownStep = sequence.GetTotalCount();
        while (sequence.HasNext()) {
            const size_t index = sequence.GetCompletedCount();
            if (index != shownStep) {
                // 前のステップの結果で決まる名前（サブシステム名など）を出し直してから始める
                for (size_t i = index; i < sequence.GetTotalCount(); ++i) {
                    splash.SetStepLabel(i, sequence.GetStepLabel(i));
                }
                splash.BeginStep(index);
                shownStep = index;
            }

            // 非表示のメインウィンドウにもメッセージを溜めない
            winApp_->ProcessMessage();

            // 起動時の例外はここで名前を残さないと何も分からないまま落ちる。
            // 握り潰さずに投げ直し、ダンプ出力は CrashDump に任せる
            const std::string stepLabel = sequence.GetStepLabel(index);
            try {
                sequence.Step();
            }
            catch (const std::exception& e) {
                Logger::GetInstance().Logf(LogLevel::Error, LogCategory::System,
                    "[Startup] ステップで例外が発生しました: {} ({})", stepLabel, e.what());
                Logger::GetInstance().Flush();
                throw;
            }
            catch (...) {
                Logger::GetInstance().Logf(LogLevel::Error, LogCategory::System,
                    "[Startup] ステップで不明な例外が発生しました: {}", stepLabel);
                Logger::GetInstance().Flush();
                throw;
            }

            if (sequence.GetCompletedCount() > index) {
                splash.EndStep(index, sequence.GetStepSeconds(index));
            } else {
                splash.SetStepProgress(sequence.GetCurrentStepProgress());
            }
        }

        splash.Finish();

        // 各ステップの CPU 時間を残す。起動時間の回帰はこのログの差分で追う
        sequence.LogSummary();
        sequence.SaveTimings(timingsPath);

        // シェーダキャッシュのヒット率。期待どおり無効化されたかはここで見る
        ShaderCacheStore::GetInstance().LogSummary();

        // 派生データ（テクスチャの DDS など）をどこから得たか
        DerivedData::LogSummary();

        // この起動で実際に要求されたシェーダの一覧を残す。
        // 次回のコールド起動はこれを使って並列に事前コンパイルできる
        ShaderManifest::GetInstance().Save();

        // 事前コンパイルが持っていた DXIL のメモリキャッシュを解放する。
        // ゲーム中に同じシェーダを要求する経路は無いので、持ち続けても
        // 数 MB を無駄に占有するだけ
        ShaderBlobCache::GetInstance().Clear();
        ShaderBlobCache::GetInstance().SetEnabled(false);

        // ネストしたスコープ（CORE_CPU_SCOPE）まで含めたツリー。
        // どこが「重い」でどこが「待ち」かはここで切り分ける
        CpuProfiler::GetInstance().LogReport("起動シーケンス");

        // ロゴのアニメーションの途中なら、終わるまで待つ
        while (!splash.IsReadyToLeave()) {
            winApp_->ProcessMessage();
            ::Sleep(1);
        }
        if (splash.HasFailed()) {
            Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System,
                "起動の画面（ロゴとメーター）を描けませんでした。画面を出さずに起動を続けました");
        }
        splash.HoldForMainWindow();
    }

    void Framework::Run()
    {
        // データの根を先に確定させる。これより前にファイルを触るものがあっても
        // 初回参照時に同じ結果へ落ち着くが、順序を読めるようにここで明示する
        ProjectPaths::Prime();

        // デバッガやプロファイラに出るメインスレッドの名前
        ::SetThreadDescription(::GetCurrentThread(), L"CoreEngine Main");

        // ──────────────────────────────────────────────────────────
        // デバッグ機能の初期化（エンジン層で自動管理）
        // ──────────────────────────────────────────────────────────

        // クラッシュダンプの登録
        CrashDump::Register();

        // メモリリークチェッカーの生成（デバッグビルドのみ）
#ifdef _DEBUG
        leakChecker_ = std::make_unique<LeakChecker>();
#endif

        // ──────────────────────────────────────────────────────────
        // エンジンコンフィグの読み込み
        // ──────────────────────────────────────────────────────────
        EngineConfig config = EngineConfig::Load();

        // スレッドプールのワーカー数の上限（どのプールより先に決める）
        uint32_t workerLimit = config.threadWorkerLimit;
        if (const std::wstring workers = CommandLine::GetValue(L"--workers"); !workers.empty()) {
            workerLimit = static_cast<uint32_t>(std::wcstoul(workers.c_str(), nullptr, 10));
        }
        ThreadBudget::SetWorkerLimit(workerLimit);

        // ──────────────────────────────────────────────────────────
        // 初期化フェーズ
        // ──────────────────────────────────────────────────────────

        // ウィンドウアプリケーションの生成。
        // この時点ではウィンドウを表示しない（WinApp::ShowMainWindow のコメント参照）
        winApp_ = std::make_unique<WinApp>();
        winApp_->Initialize(config.windowWidth, config.windowHeight, config.GetWindowTitleWide().c_str());

#ifdef CORE_EDITOR
        // 開くプロジェクトが決まっていなければ、ランチャーで選ぶ（閉じられたら終わる）
        if (!ProjectPaths::IsProjectSpecified() && !Editor::ProjectLauncher::Run(*winApp_, config)) {
            winApp_->CloseAppWindow();
            winApp_.reset();
#ifdef _DEBUG
            leakChecker_.reset();
#endif
            return;
        }

        // 開くプロジェクトを最近のプロジェクトの一覧に記録する
        Editor::ProjectList recentProjects;
        recentProjects.Load();
        recentProjects.MarkOpened(ProjectPaths::ProjectRoot());
        recentProjects.Save();
#endif

        // エンジンとゲームの初期化を「1 ステップずつ進められる列」に組み立ててから回す。
        // 一息に実行するとその間メッセージポンプが回らず「応答なし」になるため
        engineSystem_ = std::make_unique<EngineSystem>();

        StartupSequence sequence;
        engineSystem_->BuildStartupTasks(sequence, winApp_.get(), config,
            // ゲーム固有のアセット先読み。エンジン側の都合の良い位置
            //（ModelManager 生成直後・シェーダコンパイル前）へ差し込まれる
            [this](StartupSequence& s) { BuildPreloadTasks(s); });
        sequence.BeginPhase(StartupPhase::Scene);
        BuildStartupTasks(sequence);   // ゲーム固有の初期化（派生クラスで実装）

        // 別スレッドで作っているレイトレの State Object（影と水面）を、窓を出す前に待つ
        sequence.Add("レイトレのパイプラインの完成待ち", [this] {
            if (RenderDomainContext* domain = engineSystem_->GetRenderDomainContext()) {
                domain->WaitForRayTracingPipelines();
            }
        });

        SplashScreen splash;
        RunStartupSequence(sequence, splash);

#if defined(_DEBUG)
        CORE_PROFILE_APP_INFO(std::format("CoreEngine v{}（Debug 版の記録。数字は Development より大きく出る）", kEngineVersion));
#else
        CORE_PROFILE_APP_INFO(std::format("CoreEngine v{}（Development）", kEngineVersion));
#endif
        CORE_PROFILE_APP_INFO("プロジェクト: " + ProjectSettings::Get().GetProjectName());

        // 窓のタイトルを、開いているプロジェクトの名前にする（エディタでは頭にエンジンの名前を付ける）
        const std::wstring projectName = Logger::GetInstance().Utf8ToWide(ProjectSettings::Get().GetProjectName());
#ifdef CORE_EDITOR
        const std::wstring title = config.GetWindowTitleWide() + L" — " + projectName;
#else
        const std::wstring title = projectName;
#endif
        ::SetWindowTextW(winApp_->GetHwnd(), title.c_str());

        // 最初のフレームを描ける状態になったのでメインウィンドウを表示する
        winApp_->ShowMainWindow();

#ifdef CORE_EDITOR
        // 使わなくなったキャッシュを裏のスレッドで片付ける
        if (!CookedPath::IsCookedBuild()) {
            Editor::CacheCleanup::Start();
        }
#endif

        // ──────────────────────────────────────────────────────────
        // ゲームループ
        // ──────────────────────────────────────────────────────────

        int framesUntilReveal = splash.IsVisible() ? kFramesUnderSplash : 0;
        while (true) {
            // ウィンドウメッセージ処理
            if (winApp_->ProcessMessage()) {
                break; // WM_QUIT メッセージが来たら終了
            }

            // エンジンシステムのフレーム開始処理
            {
                CORE_PROFILE_ZONE("BeginFrame");
                engineSystem_->BeginFrame();
            }

            // ゲーム固有の更新処理（派生クラスで実装）
            {
                CORE_PROFILE_ZONE("Update");
                const auto updateStarted = std::chrono::steady_clock::now();
                Update();
                const std::chrono::duration<float, std::milli> updateElapsed =
                    std::chrono::steady_clock::now() - updateStarted;
                EngineStats::GetInstance().GetFrameTimings().updateMs = updateElapsed.count();
            }

            // ゲーム固有の描画処理（派生クラスで実装）
            {
                CORE_PROFILE_ZONE("PrepareRender");
                PrepareRender();
            }
            {
                CORE_PROFILE_ZONE("Render");
                engineSystem_->ExecuteRenderPipeline();
            }

            // エンジンシステムのフレーム終了処理
            {
                CORE_PROFILE_ZONE("EndFrame");
                engineSystem_->EndFrame();
            }

            if (framesUntilReveal > 0 && --framesUntilReveal == 0) {
                splash.FadeOut();
            }
        }

        // ──────────────────────────────────────────────────────────
        // 終了フェーズ
        // ──────────────────────────────────────────────────────────

        // 起動の画面が覆っている間に閉じられたら、ここで外す
        splash.Close();

#ifdef CORE_EDITOR
        Editor::CacheCleanup::Stop();
#endif

        // 起動の後でコンパイルしたシェーダも一覧に足す
        ShaderManifest::GetInstance().Save();

        // ゲーム固有の終了処理（派生クラスで実装）
        Finalize();

        // エンジンシステムの終了処理
        engineSystem_->Finalize();

        // ウィンドウアプリケーションの終了処理
        winApp_->CloseAppWindow();

        // Run 終了前に明示破棄し、終了順を安定させる
        engineSystem_.reset();
        winApp_.reset();

#ifdef _DEBUG
        leakChecker_.reset();
#endif

        // 起動し直しを頼まれていれば、終わりの処理が済んだここで起動する
        Relaunch::RunIfRequested();
    }
}
