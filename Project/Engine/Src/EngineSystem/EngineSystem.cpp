#include "pch.h"
#include "EngineSystem.h"
#include "Subsystem/RayTracingSubsystem.h"
#include "Script/ScriptSubsystem.h"
#include "UI/UIPointer.h"
#include "Graphics/Render/GameOutputWindow.h"

#ifdef CORE_EDITOR
#include "Settings/EditorSettingsSubsystem.h"
#include "Editor/Remote/RemoteControlSubsystem.h"
#endif
// ImGui 無しビルドでも CVar の保存値を適用するために常に必要
#include "Settings/CVarSettingsSection.h"
#include "Graphics/Water/WaterSettingsMigration.h"
#include "Utility/CVar/CVarRegistry.h"
#include "Factory/GraphicsComponentFactory.h"
#include "Factory/CoreComponentFactory.h"
#include "Startup/StartupSequence.h"
#include "EngineSystem/PlaybackState.h"
#include "Graphics/Shader/Cache/ShaderCacheStore.h"
#include "Graphics/Shader/Cache/ShaderManifest.h"
#include "Graphics/Shader/ShaderPrewarm.h"
#include <cstring>
#include <format>

// ユーティリティ
#include "Utility/Random/RandomGenerator.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Profiler/ProfileZone.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "Graphics/Texture/Derived/TextureDerivedData.h"

// EngineSystem が直接使う型
// （EngineSystem.h はサービス型ヘッダを配らないので、使う型は自分で include する）
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Render/RenderManager.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/Texture/TextureManager.h"
#include "Graphics/Material/ShaderMaterialLibrary.h"
#include "Graphics/RHI/Command/UploadContext.h"
#include "Graphics/Render/RenderTarget/SceneDepth.h"
#include "Graphics/Render/Render.h"
#include "Graphics/PostEffect/Effect/PostEffectManager.h"
#include "Graphics/Render/RenderingTechnique/RenderingTechniqueManager.h"
#include "Graphics/Model/ModelManager.h"
#include "Audio/AudioSystem.h"
#include "Input/InputManager.h"
#include "Utility/FrameRate/FrameRateController.h"
#include "Utility/FrameRate/Time.h"

#if defined(CORE_EDITOR) && defined(USE_PIX)
#include "Graphics/RHI/Debug/PixCapture.h"
#endif

// レンダーパイプライン
// 具象パス型（ASBuildPass / GBufferPass / …）を知るのは
// DefaultRenderPipelineBuilder.cpp だけ。ここへ include を戻さないこと
//（EngineSystem.h を include する全ファイルの再コンパイル対象になる）
#include "Graphics/Render/Pass/RenderPipeline.h"
#include "Graphics/Render/Pass/DefaultRenderPipelineBuilder.h"

// Hi-Z オクルージョンカリング
#include "Graphics/Render/Culling/HiZOcclusionSystem.h"

// レイトレーシング
#include "Graphics/Render/RenderDomainContext.h"
#include "Graphics/Atmosphere/AtmosphereManager.h"
#include "Graphics/RayTracing/AccelerationStructureManager.h"

#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/GameObject.h"
#include "Reflection/TypeDescriptor.h"
#include "Utility/Path/ProjectPaths.h"
#include "Scene/SceneManager.h"
#include "Camera/View/ViewInfo.h"
#include "EngineSystem/EngineConfig.h"


namespace CoreEngine
{
    namespace
    {
        /// @brief 型の並び
        template <typename... Ts>
        struct TypeList {
            /// 並びの型の数
            static constexpr size_t kCount = sizeof...(Ts);
        };

        /// @brief エンジンが持つサブシステム（この順に生成して初期化する）
#ifdef CORE_EDITOR
        // エディタ設定の自動保存（EditorSettingsSubsystem）はセクション登録元より先に生成しておく
        using EngineSubsystems = TypeList<RayTracingSubsystem, ScriptSubsystem, EditorSettingsSubsystem,
            DebugSubsystem, Editor::RemoteControlSubsystem>;
#else
        using EngineSubsystems = TypeList<RayTracingSubsystem, ScriptSubsystem>;
#endif // CORE_EDITOR
    }

    EngineSystem::EngineSystem() = default;
    EngineSystem::~EngineSystem() = default;

    void EngineSystem::SetSceneManager(SceneManager* sceneManager)
    {
        serviceRegistry_.Register<SceneManager>(sceneManager);
    }

    SceneManager* EngineSystem::GetSceneManager() const
    {
        return serviceRegistry_.Get<SceneManager>();
    }

    void EngineSystem::AdoptRenderDomain(FactoryKey, std::unique_ptr<RenderDomainContext> domain,
        std::unique_ptr<HiZOcclusionSystem> hiZOcclusion)
    {
        renderDomainContext_ = std::move(domain);
        hiZOcclusionSystem_ = std::move(hiZOcclusion);
    }

    void EngineSystem::BuildStartupTasks(
        StartupSequence& sequence,
        WinApp* winApp,
        const EngineConfig& config,
        const std::function<void(StartupSequence&)>& buildPreloadTasks)
    {
        sequence.BeginPhase(StartupPhase::Prepare);
        sequence.Add("基盤: COM / ログ / アセットデータベース", [this, winApp, config] {
            // COMの初期化
            CoInitializeEx(0, COINIT_MULTITHREADED);

            // ログシステムの初期化（最初に実行）
            // ここが済むまで StartupSequence もログを出せないので、
            // このステップは必ず先頭に置くこと
            Logger::GetInstance().Initialize();

            // どこへ読み書きするかを最初に残す。起動方法で保存先が変わって
            // いないことを、ログだけで確かめられるようにするため
            Logger::GetInstance().Logf(LogLevel::Info, LogCategory::System,
                "エンジンの根: {} ／ プロジェクトの根: {} （{}）",
                Logger::GetInstance().PathToUtf8(ProjectPaths::EngineRoot()),
                Logger::GetInstance().PathToUtf8(ProjectPaths::ProjectRoot()),
                ProjectPaths::ResolutionNote());

            // WinAppのインスタンスを保持
            winApp_ = winApp;

            // アセットデータベースの初期化（テクスチャ読み込みより先に必要）
            AssetDatabase::GetInstance().Initialize();

            // 古い置き場に残った画像のキャッシュを消す（テクスチャを読み込む前）
            TextureDerivedData::RemoveLegacyCache();

            // コンパイル済み DXIL のディスクキャッシュ。
            // 最初のシェーダコンパイル（レンダードメインのステップ）より前に
            // 用意しておく必要がある
            ShaderCacheStore::GetInstance().Initialize(
                ProjectPaths::EngineIntermediate("ShaderCache"),
                config.enableShaderCache);

            // 「実際にコンパイルされるシェーダ」の一覧。次回の起動で並列に
            // 事前コンパイルするために使う。DXIL キャッシュとは別の場所に置く
            //（キャッシュを消して再コンパイルさせる操作で一覧まで消えると、
            //  一番効いてほしい場面で事前コンパイルが効かなくなる）
            ShaderManifest::GetInstance().Initialize(
                ProjectPaths::EngineIntermediate("ShaderManifest.txt"),
                config.enableShaderCache);
        });

        // フレームレート制御（最初に初期化）
        sequence.Add("フレームレート制御", [this] { CreateFrameRateController(); });

        // オーディオはグラフィックスに一切依存しないので、ここで裏の初期化を始めてしまう。
        // 以降のシェーダコンパイル数秒の裏に隠れる（このステップ自体は即座に戻る）
        sequence.Add("オーディオ（非同期開始）", [this] { CreateAudioComponents(); });

#if defined(CORE_EDITOR) && defined(USE_PIX)
        // PIX GPU キャプチャ DLL をロード（D3D12 デバイス作成より前に必要）
        // DLL がロードされると全 D3D12 API がフックされ ~33% のオーバーヘッドが発生するため、
        // コンフィグで明示的に有効化された場合のみロードする
        if (config.enablePixRuntime) {
            sequence.Add("PIX ランタイム", [] { PixCapture::LoadPixRuntime(); });
        }
#endif

        // グラフィックス関連（起動時間の大半。ファクトリ側でさらに細かく割る）。
        // 「デバイス + アセット土台 → シェーダ事前コンパイル → ゲームの先読み
        //   → レンダラー群」の順に並べる。
        sequence.BeginPhase(StartupPhase::Device);
        auto graphicsState = GraphicsComponentFactory::BuildFoundationTasks(sequence, *this, config);

        // シェーダを全部まとめて並列にコンパイルし、DXIL を用意しておく。
        // 以降のレンダラー群（PSO 生成 20 箇所以上）はキャッシュヒットで済む。
        // モデル先読みより前に置くのは、並べると両方が CPU を食い合って
        // どちらのワーカーも半分の幅しか使えなくなるため（意図的に直列の phase へ分けた）。
        sequence.BeginPhase(StartupPhase::Shader);
        sequence.Add("シェーダ事前コンパイル（並列）", [] {
            ShaderPrewarm::Run();
        });

        sequence.BeginPhase(StartupPhase::Asset);
        if (buildPreloadTasks) {
            buildPreloadTasks(sequence);
        }
        sequence.BeginPhase(StartupPhase::Renderer);
        GraphicsComponentFactory::BuildRendererTasks(sequence, *this, std::move(graphicsState));

        sequence.BeginPhase(StartupPhase::System);
        sequence.Add("入力", [this] { CreateInputComponents(); });

        // ライト関連（GraphicsComponents 後に初期化）
        sequence.Add("ライト", [this] { CreateLightComponents(); });

        sequence.Add("乱数生成器", [this] { RandomGenerator::GetInstance().Initialize(); });

        // ──────────────────────────────────────────────────────────
        // サブシステム登録 + 1 個ずつ初期化
        // ──────────────────────────────────────────────────────────
        // 「全部生成してから初期化」の順序は崩さないこと。
        // 初期化時点で全サブシステムが生成済みである前提のコードがある。
        sequence.Add("サブシステム生成", [this] {
            RegisterSubsystems(EngineSubsystems{});
        });

        // 生成ステップが積む個数は静的に決まるので、インデックス指定で
        // 1 サブシステム 1 ステップに切り出せる。
        // （実行中にステップを追加すると StartupSequence の内部 vector が
        //   再確保され、実行中エントリの参照が壊れるので絶対にやらない）
        constexpr size_t kSubsystemCount = EngineSubsystems::kCount;
        for (size_t i = 0; i < kSubsystemCount; ++i) {
            sequence.Add(
                // 表示名は実行直前に問い合わせられるので、生成ステップ後なら実名が出る（生成前は何番目かを出す）
                [this, i]() -> std::string {
                    if (i < subsystems_.size()) {
                        return std::string("サブシステム: ") + subsystems_[i]->GetName();
                    }
                    return std::format("サブシステム {} / {}", i + 1, EngineSubsystems::kCount);
                },
                [this, i, config] {
                    if (i < subsystems_.size()) {
                        subsystems_[i]->Initialize(this, config);
                    }
                });
        }

#ifndef CORE_EDITOR
        // ImGui 無しビルドには EditorSettingsSubsystem が無く、セクション登録時の
        // CVar 復元経路ごと落ちるため、そのままだと全 CVar がコード既定値になる。
        // 較正済みのプロジェクト設定はゲームの見た目そのものなので、保存はせず
        // 読み込みだけをここで行う（DebugSubsystem::Initialize と同じ順番＝
        // サブシステム初期化直後に適用され、Debug ビルドと同じ結果になる）
        sequence.Add("CVar プロジェクト設定の適用", [] {
            // 古い版のプロジェクト設定にある水の性質と風を、各シーンへ移してから読む
            WaterSettingsMigration::MigrateProject();
            CVarSettingsSection::LoadProjectConfigFile();
            // 静的初期化中（main より前）に溜まった CVar の警告をログへ流す
            CVarRegistry::Get().FlushPendingWarnings();
            CVarSettingsSection::LogOverriddenCVars();
        });
#endif // !CORE_EDITOR

        sequence.Add("型記述子の登録確認", [] {
            auto& registry = Reflection::TypeRegistry::Get();
            registry.FlushPendingWarnings();

            size_t propertyCount = 0;
            for (const auto* type : registry.GetAll()) {
                propertyCount += type->properties.size();
            }
            Logger::GetInstance().Logf(LogLevel::Info, LogCategory::System,
                "TypeRegistry: {} 型 / {} プロパティを登録",
                registry.GetAll().size(), propertyCount);
        });

        sequence.Add("コンポーネントファクトリの解決", [] {
            auto& factory = ComponentFactory::Get();
            factory.Prime();
            Logger::GetInstance().Logf(LogLevel::Info, LogCategory::System,
                "ComponentFactory: {} 型を登録", factory.GetRegisteredCount());
        });

        sequence.Add("GameObject へのエンジン参照", [this] { GameObject::SetEngine(this); });

        // デフォルトレンダーパイプラインの構築
        sequence.Add("レンダーパイプライン構築", [this] { BuildDefaultRenderPipeline(); });
    }

    void EngineSystem::Finalize()
    {
        // サブシステムを登録の逆順で終了処理
        for (auto it = subsystems_.rbegin(); it != subsystems_.rend(); ++it) {
            (*it)->Finalize();
        }
        // 破棄する実体を指したままのインデックスを残さないよう、所有より先に引き剥がす
        subsystemIndex_.Clear();
        subsystems_.clear();

        // 起動時に仕掛けたモデル先読みがまだ走っている可能性があるので、
        // TextureManager / GraphicsCore を壊す前に必ず合流させる
        if (auto* modelManager = GetService<ModelManager>()) {
            modelManager->WaitForPreload();
        }

        // TextureManager
        TextureManager::GetInstance().Clear();

        // AssetDatabaseの終了処理
        AssetDatabase::GetInstance().Finalize();

        // Hi-Z オクルージョンカリングの GPU リソースを解放する
        // （GraphicsCore 破棄前に明示解放しないと LeakChecker の ReportLiveObjects に報告される。
        //   インスタンス自体は ~ModelVisibility の UnregisterTarget が空振りできるよう
        //   ここでは reset せず、EngineSystem のデストラクタまで生存させる）
        if (hiZOcclusionSystem_) {
            hiZOcclusionSystem_->Shutdown();
        }

        // RenderDomainContext を先にシャットダウンしてから GraphicsCore を解放する
        if (renderDomainContext_) {
            renderDomainContext_->Shutdown();
            renderDomainContext_.reset();
        }

        renderPipeline_.reset();

        while (!componentOwners_.empty()) {
            componentOwners_.back().reset();
            componentOwners_.pop_back();
        }
        serviceRegistry_.Clear();

        // COMの解放
        CoUninitialize();

        // 非同期ロガーを明示的に停止し、終了時の待ち状態を防ぐ。
        Logger::GetInstance().Shutdown();
    }

    void EngineSystem::BeginFrame()
    {
        // 再生の開始・停止とコマ送りの要求を取り込む（停止ではシーンを再生前の状態へ読み直す）
        PlaybackStateManager::GetInstance().BeginFrame();

        // 再生を止めたらマテリアルの値をファイルの中身へ戻す（エディタでは .mat とシェーダの更新も見る）
        ShaderMaterialLibrary::GetInstance().BeginFrame();

        // フレームレート制御の開始
        if (auto* frameRate = GetService<FrameRateController>()) {
            frameRate->BeginFrame();
        }

        // RenderManagerの描画キューをクリア（前フレームのコマンドを削除）
        if (auto* renderManager = GetService<RenderManager>()) {
            renderManager->ClearQueue();
        }

        // 入力の更新
        //（Esc による終了は WinApp::WindowProc / GameOutputWindow::WindowProc が
        //  ウィンドウメッセージとして処理する。DirectInput は DISCL_FOREGROUND で
        //  本体ウィンドウに結び付いており、別ウィンドウにフォーカスがある間は拾えないため）
        if (auto* inputManager = GetService<InputManager>()) {
            CORE_PROFILE_ZONE("Input");
            inputManager->Update();

            // ゲーム画面の上のポインタを決める（UI の当たり判定より前）
            const GameOutputWindow* outputWindow = nullptr;
#ifdef CORE_EDITOR
            if (auto* debug = GetDebugSubsystem()) {
                outputWindow = &debug->GetGameOutputWindow();
            }
#endif
            UIPointer::Get().Update(winApp_, inputManager, outputWindow);
        }

        // オーディオの更新（フェードの進行と、鳴り終わった再生スロットの回収）。
        // ポーズ中もフェードは進めたいので UnscaledDeltaTime を渡す
        if (auto* audioSystem = GetService<AudioSystem>()) {
            CORE_PROFILE_ZONE("Audio");
            audioSystem->Update(Time::UnscaledDeltaTime());
        }

        // 全サブシステムのフレーム開始処理
        CORE_PROFILE_ZONE("Subsystems BeginFrame");
        for (auto& sys : subsystems_) {
            CORE_PROFILE_ZONE_TRANSIENT(sys->GetName());
            sys->BeginFrame();
        }
    }

    void EngineSystem::EndFrame()
    {
        // 全サブシステムのフレーム終了処理（登録の逆順）
        {
            CORE_PROFILE_ZONE("Subsystems EndFrame");
            for (auto it = subsystems_.rbegin(); it != subsystems_.rend(); ++it) {
                CORE_PROFILE_ZONE_TRANSIENT((*it)->GetName());
                (*it)->EndFrame();
            }
        }

        // コマ送りで進めた 1 フレームをここで閉じ、一時停止へ戻す
        PlaybackStateManager::GetInstance().EndFrame();

        // VSync有効時はフレームレート制御の終了処理は不要
        // Present(1, 0)が自動的に60Hzに同期してくれる
    }

    void EngineSystem::ExecuteRenderPipeline()
    {
        if (!renderPipeline_) {
            return;
        }

        // サブシステムキャッシュ（フレーム内再利用）
        auto* rayTracing = GetSubsystem<RayTracingSubsystem>();

        auto* dx = GetService<GraphicsCore>();
        auto* renderManager = GetService<RenderManager>();
        auto* render = GetService<Render>();
        auto* sceneManager = GetService<SceneManager>();

        // 描く大きさが変わるときは絵を作り直すので、コマンドを積み始める前に決める
        if (renderDomainContext_) {
            renderDomainContext_->UpdateRenderScale();
        }

        // ===== フレーム開始 =====
        // フレーム番号・記録先コマンドリスト・前フレームの後始末をここで確定し、
        // 以降は RenderContext 経由で配る
        // 各パス／レンダラーが dxCommon->GetCommandList() を呼ぶと供給点がその数だけ増え、
        // コマンドリストを複数化したときに全箇所を直す羽目になる。
        const FrameContext frame = [dx] {
            CORE_PROFILE_ZONE("GraphicsCore::BeginFrame");
            return dx ? dx->BeginFrame() : FrameContext{};
        }();
        ID3D12GraphicsCommandList* cmdList = frame.cmdList;

        // レンダリングコンテキストの構築
        FrameBlackboard frameBlackboard;
        RenderContext context;
        context.dxCommon = dx;
        context.cmdList = cmdList;
        context.renderManager = renderManager;
        context.rayTracingSubsystem = rayTracing;
        context.sceneManager = sceneManager;
        context.postEffectManager = GetService<PostEffectManager>();
        context.renderingTechniqueManager = GetService<RenderingTechniqueManager>();
        context.lightManager = GetService<LightManager>();
        context.frameBlackboard = &frameBlackboard;
        context.modelManager = GetService<ModelManager>();

        // ドメイン固有マネージャ（GBuffer / DXR / 水面 / 大気 / 雲 / 深度）は
        // 所有者である RenderDomainContext 自身に注入させる。
        // ここへ個別の代入を書き戻すと、ドメインマネージャを 1 つ増やすたびに
        // EngineSystem の編集が必要になる
        if (renderDomainContext_) {
            CORE_PROFILE_ZONE("PopulateRenderContext");
            renderDomainContext_->PopulateRenderContext(context);
        }

        // フレーム番号は FrameSync が単一ソース（EngineSystem 側で別に数えない）
        context.frameNumber = frame.frameNumber;

        // ゲームの更新を終えた後の全ライトの値を GPU へ送る
        // （影・霧・映り込みがライトを選ぶときに見る値とそろえる）
        if (context.lightManager) {
            CORE_PROFILE_ZONE("LightManager::UpdateAll");
            context.lightManager->UpdateAll();
        }

        // RenderTargetManager はビュー確定より前に必要（TAA 履歴ターゲット等の判定に使う）
        if (render) {
            context.renderTargetManager = render->GetRenderTargetManager();
        }

        // ===== 今フレームのビューを確定する =====
        // ここで作った ViewInfo が「フレーム内の唯一の真実」になる。以降、描画・カリング・
        // 深度復元・RT はカメラを直接読まず frameViews から行列を取る。
        FrameViews frameViews;
        {
            CORE_PROFILE_ZONE("PrepareFrameViews");
            renderPipeline_->PrepareFrameViews(context, frameViews);
        }
        context.frameViews = &frameViews;
        if (renderManager) {
            renderManager->SetFrameViews(&frameViews);
        }

        // ポストエフェクトへ今フレームの文脈を配る。ビュー確定後のここが唯一の呼び出し点
        if (context.postEffectManager) {
            CORE_PROFILE_ZONE("PostEffect PrepareFrame");
            PostEffectFrameContext postEffectContext;
            postEffectContext.view = &frameViews.GameView();
            postEffectContext.deltaTime = Time::DeltaTime();
            postEffectContext.unscaledDeltaTime = Time::UnscaledDeltaTime();
            if (context.atmosphereManager) {
                postEffectContext.sunDirection = context.atmosphereManager->GetSunDirection();
                postEffectContext.sunDirectionValid = true;
                postEffectContext.sunAngularRadiusRad =
                    context.atmosphereManager->GetParameters().sunDiskAngularRadiusDeg * MathCore::Constants::kDegToRad;
                postEffectContext.sunDiskLuminanceScale = context.atmosphereManager->GetParameters().sunDiskLuminanceScale;
            }
            context.postEffectManager->PrepareFrame(postEffectContext);
        }

        if (context.sceneDepth) {
            frameBlackboard.SetResource(
                FrameBlackboard::SceneDepth,
                context.sceneDepth->GetDepthSRVHandle(),
                &context.sceneDepth->Resource());
        }

        // サブシステムへ描画の開始を伝える（計測器を文脈へ入れるなど）
        {
            CORE_PROFILE_ZONE("Subsystems BeginRender");
            for (const auto& subsystem : subsystems_) {
                CORE_PROFILE_ZONE_TRANSIENT(subsystem->GetName());
                subsystem->BeginRender(context, frame);
            }
        }

        // Hi-Z オクルージョンカリング: 完了済みリングスロットの可視性 Readback を反映する。
        // AABB 収集と遮蔽スキップの適用は GameView の構築中だけ有効にする
        HiZOcclusionSystem* hiZOcclusion = hiZOcclusionSystem_.get();
        assert(hiZOcclusion && "HiZOcclusionSystem must be created by GraphicsComponentFactory");
        {
            CORE_PROFILE_ZONE("HiZOcclusion BeginFrame");
            hiZOcclusion->BeginFrame(frame.frameIndex);
        }

        // DXR BLAS / TLAS 構築は ASBuildPass（FrameSetup フェーズ）として
        // GameView の RenderGraph 内で行われる。

        // GameView の主要描画は ShadowMap を含む RenderGraph へ統一して実行する。
        // パス別のタイミングは RenderGraph::Execute が各パス名で自動計測する
        // （EngineProfileScope でまとめて計測すると個別パスの内訳が失われるため使わない）。
        hiZOcclusion->SetCollectEnabled(true);
        renderPipeline_->ExecuteView(context);
        hiZOcclusion->SetCollectEnabled(false);

        // 描画（AerialPerspective 合成を含む）が完了したので、
        // ドメインマネージャのフレーム状態を後始末させる。
        // 個別機能（大気・雲）の都合はマネージャ側が持つ。ここへ機能名の分岐を書き戻さないこと
        if (renderDomainContext_) {
            CORE_PROFILE_ZONE("RenderDomain EndFrame");
            renderDomainContext_->EndFrame(context.lightManager);
        }

        if (sceneManager) {
            CORE_PROFILE_ZONE("FinalizeRenderFrame");
            sceneManager->FinalizeRenderFrame();
        }

        // サブシステムへ描画の終わりを伝える（登録の逆順・コマンドリストを閉じる前）
        {
            CORE_PROFILE_ZONE("Subsystems EndRender");
            for (auto it = subsystems_.rbegin(); it != subsystems_.rend(); ++it) {
                CORE_PROFILE_ZONE_TRANSIENT((*it)->GetName());
                (*it)->EndRender(frame);
            }
        }
        {
            CORE_PROFILE_ZONE("Subsystems BeforePresent");
            for (const auto& subsystem : subsystems_) {
                CORE_PROFILE_ZONE_TRANSIENT(subsystem->GetName());
                subsystem->BeforePresent(frame);
            }
        }

        // ===== フレーム終了 =====
        // バックバッファを PRESENT へ戻し、Close / Execute / Signal / Present / 次フレーム準備を行う
        if (render) {
            CORE_PROFILE_ZONE("Render::FinalizeFrame");
            render->FinalizeFrame();
        }
        if (dx) {
            dx->EndFrame();
        }

        // DXR の退避リソースを遅延解放キューへ預ける
        // （EndFrame() で今フレームを Signal した後に呼ぶこと。前だとフェンス値がずれる）
        if (auto* asMgr = context.accelerationStructureManager; asMgr && dx) {
            CORE_PROFILE_ZONE("MoveRetiredResources");
            asMgr->MoveRetiredResourcesTo(dx->DeferredRelease(), dx->Frame().LastSignaledValue());
        }

        // サブシステムへフレームの提示が済んだことを伝える
        {
            CORE_PROFILE_ZONE("Subsystems AfterPresent");
            for (const auto& subsystem : subsystems_) {
                CORE_PROFILE_ZONE_TRANSIENT(subsystem->GetName());
                subsystem->AfterPresent();
            }
        }

        // frameViews はこの関数のローカル。フレーム外から参照されないよう参照を切る。
        if (renderManager) {
            renderManager->SetFrameViews(nullptr);
        }
    }

    // ──────────────────────────────────────────────────────────
    // コンポーネント作成ヘルパーメソッド
    // ──────────────────────────────────────────────────────────

#pragma region コンポーネントヘルパーメソッド

    void EngineSystem::CreateFrameRateController()
    {
        CoreComponentFactory::SetupFrameRate(*this);
    }

    void EngineSystem::CreateInputComponents()
    {
        CoreComponentFactory::SetupInput(*this);
    }

    void EngineSystem::CreateAudioComponents()
    {
        CoreComponentFactory::SetupAudio(*this);
    }

    void EngineSystem::CreateLightComponents()
    {
        CoreComponentFactory::SetupLight(*this);
    }

    void EngineSystem::BuildDefaultRenderPipeline()
    {
        // パイプラインの所有は EngineSystem、構成の中身は Pass モジュール側の責務。
        // 標準パス列を足す・並べ替える編集は DefaultRenderPipelineBuilder.cpp で完結し、
        // ここは変更されない。
        renderPipeline_ = std::make_unique<RenderPipeline>();
        DefaultRenderPipelineBuilder::Build(*renderPipeline_, hiZOcclusionSystem_.get());
    }

#pragma endregion
}
