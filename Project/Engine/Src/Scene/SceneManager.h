#pragma once

#include "IScene.h"
#include "SceneTransition.h"
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <functional>
#include <vector>
#include <chrono>

namespace CoreEngine
{
// 前方宣言。実体は CoreEngine::EngineSystem なので、必ず名前空間の中で宣言すること。
// 以前はグローバルスコープに書かれており、EngineSystem.h と本ヘッダを両方 include した
// 翻訳単位で `using namespace CoreEngine;` すると ::EngineSystem と衝突して
// 「あいまいなシンボル」エラーになっていた。
class EngineSystem;
class Camera;
class GameObjectManager;

/// @brief シーンの登録・切り替え・遷移演出を管理する
class SceneManager {
public:

    /// @brief 管理対象のエンジンを紐づける（シーン登録より前に呼ぶこと）
    void Initialize(EngineSystem* engine);

    /// @brief シーンを登録する
    /// @param name シーン名（Application/Assets/Scenes/シーン名 の保存データを読む）
    /// @note `Application/Assets/Scenes` にあるシーンは、初期化のときに自動で登録する。
    ///       ここで足すのは、エディタで作った直後のシーンを再起動なしで開くときだけ。
    void RegisterDataScene(const std::string& name);

    /// @brief 初期シーンを設定（トランジション無し）
    /// @param name 初期シーン名
    void SetInitialScene(const std::string& name);

    /// @brief シーンを変える関数（デフォルトトランジション）
    /// @param name 変更先のシーン名
    /// @note 遷移は Project.json の defaultTransition（無ければローディング画面 0.4 秒）
    void ChangeScene(std::string name);

    /// @brief シーンを変える関数（遷移の指定つき）
    /// @param name 変更先のシーン名
    /// @param settings 遷移の種類・秒数・UI と BGM の扱い
    void ChangeScene(std::string name, const SceneTransition::Settings& settings);

    /// @brief 引数なしの ChangeScene が使う遷移（Project.json の defaultTransition）
    static SceneTransition::Settings GetDefaultTransition();

    /// @brief シーンを変える関数（トランジション指定版）
    /// @param name 変更先のシーン名
    /// @param transitionType トランジションタイプ
    /// @param duration トランジション時間（秒）
    void ChangeScene(std::string name, SceneTransition::TransitionType transitionType, float duration = 1.0f);

    /// @brief 今すぐシーンを組み直せるか（トランジションや読み込みの途中でない）
    bool CanLoadSceneNow() const;

    /// @brief ChangeScene の頼みがまだ始まっていないか
    bool IsSceneChangePending() const { return isSceneChangeRequested_; }

    /// @brief メモリの控えからシーンを組み直す（トランジション無し・完了まで戻らない）
    /// @param name 組み直すシーン名
    /// @param snapshot オブジェクトの値の元（保存ファイルの代わりに読む）
    /// @return 組み直したら true。未登録のシーン名・トランジションや読み込みの途中なら何もせず false
    /// @note まだ始まっていないシーン切り替えの依頼は取り消す。フレームの外（先頭）から呼ぶこと。
    bool LoadSceneFromSnapshot(const std::string& name, std::shared_ptr<const SceneSnapshot> snapshot);

    /// @brief 更新処理
    void Update();

    /// @brief 描画前準備（描画キュー構築）
    /// @note 実際の描画は EngineSystem::ExecuteRenderPipeline() 側で
    ///       RenderGraph の各パスが行う。
    void PrepareRender();

    /// @brief フレーム描画終了時の後処理（描画キュー破棄・削除オブジェクト cleanup）
    void FinalizeRenderFrame();

    /// @brief シーンの終了処理
    void Finalize();

    /// @brief 指定した名前のシーンが存在するか確認する関数
    /// @param name シーン名
    /// @return true: 存在する, false: 存在しない
    bool HasScene(const std::string& name) const;

    /// @brief 現在のシーン名を取得
    /// @return 現在のシーン名（シーンが無い場合は"None"）
    std::string GetCurrentSceneName() const;

    /// @brief 今のシーン（読み込みの途中は、組み立て中のシーン）
    IScene* GetCurrentScene() const { return currentScene_ ? currentScene_.get() : pendingScene_.get(); }

    /// @brief シーンを組み直した回数（シーンの切り替えと、再生を止めて組み直すたびに 1 増える）
    /// @details 前のフレームの結果を持ち越す処理が、シーンが替わったことを知るのに使う
    uint64_t GetSceneLoadCount() const { return sceneLoadCount_; }

    /// @brief 登録されているすべてのシーン名を取得
    /// @return シーン名のリスト
    std::vector<std::string> GetAllSceneNames() const;

    /// @brief トランジション中か確認
    /// @return true: トランジション中, false: 待機中
    bool IsTransitioning() const;

    /// @brief トランジションをスキップ（デバッグ用）
    void SkipTransition();

    /// @brief シーントランジションを取得する
    /// @return トランジション。Initialize 前は nullptr
    /// @details ローディング画面の差し替え（SceneTransition::SetLoadingScreen）など、
    ///          遷移そのものの設定をゲーム側から行うための口
    SceneTransition* GetTransition() const { return sceneTransition_.get(); }

    /// @brief Gameビュー用3Dカメラを取得
    Camera* GetGameViewCamera3D() const;

    /// @brief ゲーム視点の3Dカメラを取得（エディタ視点で覗いていても変わらない）
    Camera* GetGameCamera3D() const;

    /// @brief 現在シーンのオブジェクトマネージャーを取得
    GameObjectManager* GetCurrentGameObjectManager() const;

private:
    /// @brief 開けるシーンの名前（中身はすべて保存データが決める）
    std::set<std::string> sceneNames_;

    std::unique_ptr<IScene> currentScene_ = nullptr;
    std::string currentSceneName_ = "None"; // 現在のシーン名を保持
    uint64_t sceneLoadCount_ = 0; // シーンを組み直した回数

    //エンジンクラスのポインタ
    EngineSystem* engine_ = nullptr; // エンジンシステムへのポインタ

    // ──────────────────────────────────────────────────────────
    // 遅延シーン切り替え用
    // ──────────────────────────────────────────────────────────
    /// @brief 次のシーン名（遅延切り替え用）
    std::string nextSceneName_;

    /// @brief シーン切り替えリクエストフラグ
    bool isSceneChangeRequested_ = false;

    /// @brief 実際のシーン切り替えを実行（内部関数・完了まで戻らない）
    /// @param name 変更先のシーン名
    /// @param snapshot 保存ファイルの代わりに読む控え（空ならファイルから読む）
    /// @return true: 切り替えた, false: 未登録のシーン名
    bool DoChangeScene(const std::string& name, std::shared_ptr<const SceneSnapshot> snapshot = nullptr);

    /// @brief シーン読み込みを開始する（旧シーンの解放を含むステップ列を組む）
    /// @param name 読み込むシーン名
    /// @param snapshot 保存ファイルの代わりに読む控え（空ならファイルから読む）
    /// @return true: 開始した, false: 未登録のシーン名
    bool BeginSceneLoad(const std::string& name, std::shared_ptr<const SceneSnapshot> snapshot = nullptr);

    /// @brief 読み込みステップを 1 回進める
    /// @return Pending なら、待っているステップがまだ済んでいない
    StartupTaskResult StepSceneLoad();

    /// @brief 読み込み中か
    bool IsSceneLoadInProgress() const { return loadSequence_ != nullptr; }

    /// @brief 読み込みの進捗（0.0〜1.0）
    float GetSceneLoadProgress() const;

    /// @brief 現在のシーンを解放する
    void ReleaseCurrentScene();

    /// @brief 構築が済んだシーンを現在のシーンとして受け取る
    void AttachPendingScene();

    /// @brief 構築中のシーン（読み込み完了まで currentScene_ は空になる）
    std::unique_ptr<IScene> pendingScene_;
    std::string pendingSceneName_;

    /// @brief 構築ステップ列（読み込み中のみ存在する。待つステップは Pending を返して列を止める）
    std::unique_ptr<StartupSequence> loadSequence_;

    // ──────────────────────────────────────────────────────────
    // トランジション管理
    // ──────────────────────────────────────────────────────────
    /// @brief シーントランジション管理
    std::unique_ptr<SceneTransition> sceneTransition_;

    /// @brief 次のトランジションの指定
    SceneTransition::Settings nextTransition_{};
};
}
