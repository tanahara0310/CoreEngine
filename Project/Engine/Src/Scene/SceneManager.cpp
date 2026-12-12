#include "pch.h"
#include "SceneManager.h"
#include "Scene/Scene.h"
#include "Scene/SceneHierarchy.h"
#include "Scene/SceneSaveSystem.h"
#include "EngineSystem/EngineSystem.h"
#include "EngineSystem/Settings/ProjectSettings.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/Render/RenderManager.h"
#include "Graphics/Render/Pass/RenderPipeline.h"
#include "Utility/FrameRate/FrameRateController.h"
#include "Utility/FrameRate/Time.h"
#include "GameObject/GameObjectManager.h"
#include "EngineSystem/Startup/StartupSequence.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Profiler/ProfileZone.h"
#include <format>
#include <thread>


namespace CoreEngine
{
    void SceneManager::Initialize(EngineSystem* engine) {
        engine_ = engine;

        // シーントランジションの初期化
        sceneTransition_ = std::make_unique<SceneTransition>();
        sceneTransition_->Initialize(engine);

        // 保存データを持つシーンは、C++ のクラスが無くても開けるようにする
        for (const std::string& name : SceneSaveSystem::ListSavedScenes()) {
            if (!HasScene(name)) {
                RegisterDataScene(name);
            }
        }
    }

    void SceneManager::SetInitialScene(const std::string& name) {
        // トランジション無しで即座にシーンを読み込む
        DoChangeScene(name);
    }

    void SceneManager::RegisterDataScene(const std::string& name) {
        sceneNames_.insert(name);
    }

    SceneTransition::Settings SceneManager::GetDefaultTransition() {
        SceneTransition::Settings settings;
        const ProjectTransitionSettings& project = ProjectSettings::Get().GetDefaultTransition();
        if (!project.specified) {
            return settings;
        }
        if (project.type == "None") {
            settings.type = SceneTransition::TransitionType::None;
        } else if (project.type == "Fade") {
            settings.type = SceneTransition::TransitionType::Fade;
        } else if (project.type == "Effect") {
            settings.type = SceneTransition::TransitionType::Effect;
        }
        settings.effect = project.effect;
        settings.outSeconds = project.outSeconds;
        settings.inSeconds = project.inSeconds;
        settings.hideUI = project.hideUI;
        settings.duckBgm = project.duckBgm;
        return settings;
    }

    void SceneManager::ChangeScene(std::string name) {
        ChangeScene(std::move(name), GetDefaultTransition());
    }

    void SceneManager::ChangeScene(std::string name, SceneTransition::TransitionType transitionType, float duration) {
        SceneTransition::Settings settings;
        settings.type = transitionType;
        settings.outSeconds = duration;
        settings.inSeconds = duration;
        ChangeScene(std::move(name), settings);
    }

    void SceneManager::ChangeScene(std::string name, const SceneTransition::Settings& settings) {
        // Update/Draw実行中のクラッシュを防ぐため次フレームで切り替え
        nextSceneName_ = std::move(name);
        nextTransition_ = settings;
        isSceneChangeRequested_ = true;
    }

    bool SceneManager::CanLoadSceneNow() const {
        return !IsSceneLoadInProgress() && !IsTransitioning();
    }

    bool SceneManager::LoadSceneFromSnapshot(const std::string& name, std::shared_ptr<const SceneSnapshot> snapshot) {
        if (!CanLoadSceneNow() || !HasScene(name)) {
            return false;
        }

        // まだ始まっていないシーン切り替えの依頼を取り消す
        isSceneChangeRequested_ = false;
        return DoChangeScene(name, std::move(snapshot));
    }

    void SceneManager::Update() {
        // トランジション更新（ポーズやスローの影響を受けない）
        sceneTransition_->Update(Time::UnscaledDeltaTime());

        // 遅延シーン切り替えのリクエスト処理
        if (isSceneChangeRequested_ && !sceneTransition_->IsTransitioning()) {
            // トランジション開始
            sceneTransition_->StartTransition(nextTransition_);
            isSceneChangeRequested_ = false;
        }

        // シーン切り替え準備完了後は 1 フレームに 1 ステップずつ構築する
        if (sceneTransition_->IsReadyToChangeScene()) {
            if (!IsSceneLoadInProgress() && !BeginSceneLoad(nextSceneName_)) {
                sceneTransition_->OnSceneChanged(); // 未登録のシーン名
            }
            if (IsSceneLoadInProgress()) {
                StepSceneLoad();
                sceneTransition_->SetLoadProgress(GetSceneLoadProgress());
                if (!IsSceneLoadInProgress()) {
                    sceneTransition_->OnSceneChanged(); // フェードイン開始
                }
            }
        }

        // トランジションのブロック中は「ゲームの進行だけ」を止める。
        // シーンごと更新を飛ばしてはいけない。大気・雲・フォグは毎フレームの Update で
        // 「このフレーム有効」フラグを立て直しており（RenderDomainContext::EndFrame が
        // 毎フレーム落とす）、飛ばすとフェードアウトの 1 フレーム目 ―― まだ絵が
        // ほぼ素通しで見えている時点 ―― で雲・雲影・フォグが消え、
        // 露出も照明駆動測光を失って画面が明るく浮く
        if (currentScene_) {
            currentScene_->Update(sceneTransition_->IsBlocking()
                ? SceneUpdateMode::Suspended
                : SceneUpdateMode::Full);
        }
    }

    void SceneManager::PrepareRender() {
        if (currentScene_) {
            currentScene_->PrepareRender();
        }
    }

    void SceneManager::FinalizeRenderFrame() {
        if (!currentScene_) {
            return;
        }

        if (auto* renderManager = engine_->GetService<RenderManager>()) {
            renderManager->ClearQueue();
        }

        if (auto* objMgr = currentScene_->GetGameObjectManager()) {
            // 親を消したら子孫も消す
            SceneHierarchy::MarkDescendantsOfDestroyed(*objMgr);
            objMgr->CleanupDestroyed();
        }
    }

    void SceneManager::Finalize() {
        // GPUの処理完了を待機してからシーンを解放
        auto dxCommon = engine_->GetService<GraphicsCore>();
        if (dxCommon) {
            dxCommon->WaitForGpuIdle();
        }

        // DoChangeScene の旧シーン解放と同じ手順で必ず Finalize を呼んでから破棄する。
        // Finalize を経ずに reset すると、シーンが外部システムへ登録したもの
        // （EditorSettingsSubsystem のセクション・Feature の解放処理など）が
        // 解除されないまま破棄され、終了処理でダングリングポインタになる
        // 読み込み途中のシーンも畳んでから本体を解放する
        loadSequence_.reset();
        if (pendingScene_) {
            pendingScene_->Finalize();
            pendingScene_.reset();
        }

        if (currentScene_) {
            currentScene_->Finalize();
        }

        currentScene_.reset();
        currentSceneName_ = "None";
        sceneNames_.clear();

        // トランジションの解放
        sceneTransition_.reset();
    }

    bool SceneManager::HasScene(const std::string& name) const {
        return sceneNames_.find(name) != sceneNames_.end();
    }

    std::string SceneManager::GetCurrentSceneName() const {
        return currentSceneName_;
    }

    std::vector<std::string> SceneManager::GetAllSceneNames() const {
        std::vector<std::string> sceneNames;
        sceneNames.reserve(sceneNames_.size());
        for (const std::string& name : sceneNames_) {
            sceneNames.push_back(name);
        }
        return sceneNames;
    }

    bool SceneManager::IsTransitioning() const {
        return sceneTransition_ && sceneTransition_->IsTransitioning();
    }

    void SceneManager::SkipTransition() {
        if (sceneTransition_) {
            sceneTransition_->SkipTransition();
        }
    }

    Camera* SceneManager::GetGameViewCamera3D() const {
        return currentScene_ ? currentScene_->GetGameViewCamera3D() : nullptr;
    }

    Camera* SceneManager::GetGameCamera3D() const {
        return currentScene_ ? currentScene_->GetGameCamera3D() : nullptr;
    }

    GameObjectManager* SceneManager::GetCurrentGameObjectManager() const {
        return currentScene_ ? currentScene_->GetGameObjectManager() : nullptr;
    }

    bool SceneManager::DoChangeScene(const std::string& name, std::shared_ptr<const SceneSnapshot> snapshot) {
        CORE_PROFILE_ZONE("SceneManager::DoChangeScene");
        if (!BeginSceneLoad(name, std::move(snapshot))) {
            return false;
        }

        // フレームを回さない経路なので、待つステップもその場で走り切らせる。
        // 待っているあいだはワーカーの完了待ちで CPU を占有しないよう間隔を空ける
        while (IsSceneLoadInProgress()) {
            if (StepSceneLoad() == StartupTaskResult::Pending) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        CORE_PROFILE_EVENT("シーン", std::format("1 フレームの中で読み切った（{}）", name));
        CORE_PROFILE_UNSTEADY_FRAME();
        return true;
    }

    bool SceneManager::BeginSceneLoad(const std::string& name, std::shared_ptr<const SceneSnapshot> snapshot) {
        if (!HasScene(name)) {
            return false;
        }

        // 実行を始めた列へはステップを足せないので、シーン実体を先に作ってから列を組む
        pendingScene_ = std::make_unique<Scene>(name);
        pendingSceneName_ = name;
        pendingScene_->SetSceneManager(this);
        if (snapshot) {
            pendingScene_->SetRestoreSnapshot(std::move(snapshot));
        }

        loadSequence_ = std::make_unique<StartupSequence>();
        loadSequence_->Add("旧シーンの解放", [this] { ReleaseCurrentScene(); });
        pendingScene_->BuildLoadTasks(*loadSequence_, engine_);
        loadSequence_->Add("シーンの登録", [this] { AttachPendingScene(); });
        CORE_PROFILE_EVENT("シーン", std::format("読み始めた（{}）", name));
        CORE_PROFILE_UNSTEADY_FRAME();
        return true;
    }

    StartupTaskResult SceneManager::StepSceneLoad() {
        if (!loadSequence_) {
            return StartupTaskResult::Done;
        }

        const StartupTaskResult result = loadSequence_->Step();
        if (!loadSequence_->HasNext()) {
            loadSequence_.reset();
            CORE_PROFILE_EVENT("シーン", std::format("読み終えた（{}）", currentSceneName_));
            CORE_PROFILE_UNSTEADY_FRAME();
        }
        return result;
    }

    float SceneManager::GetSceneLoadProgress() const {
        return loadSequence_ ? loadSequence_->GetProgress() : 1.0f;
    }

    void SceneManager::ReleaseCurrentScene() {
        // GPUの処理完了を待機してから古いシーンを解放
        auto dxCommon = engine_->GetService<GraphicsCore>();
        if (dxCommon) {
            dxCommon->WaitForGpuIdle();
        }

        if (currentScene_) {
            currentScene_->Finalize();
        }

        currentScene_.reset();
        currentSceneName_ = "None";

        // シーン切り替え時にライトをクリア
        auto lightManager = engine_->GetService<LightManager>();
        if (lightManager) {
            lightManager->ClearAllLights();
        }

        // FPS計測をリセット（シーン切り替え時の異常値を防ぐ）
        auto frameRateController = engine_->GetService<FrameRateController>();
        if (frameRateController) {
            frameRateController->ResetFPSMeasurement();
        }
    }

    void SceneManager::AttachPendingScene() {
        currentScene_ = std::move(pendingScene_);
        currentSceneName_ = pendingSceneName_;
        ++sceneLoadCount_;
    }
}
