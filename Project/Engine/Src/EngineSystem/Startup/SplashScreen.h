#pragma once
#include <Windows.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "StartupSequence.h"

namespace CoreEngine
{
    /// @brief 起動中に出すローディング画面
    /// @details 窓は専用のスレッドが作って描き続けるので、起動のステップが重い間も止まらない。
    ///          エディタは小さな窓に工程ごとに畳んだ起動ログを、書き出したゲームはゲームの窓と同じ大きさで
    ///          エンジンのロゴのアニメーションと読み込みのメーターを出す。
    class SplashScreen {
    public:
        /// @brief 画面の作り
        enum class Style {
            Editor, ///< 左に画像とロゴ、右に工程で畳んだ起動ログ（エディタ用）
            Game,   ///< エンジンのロゴのアニメーションと、下に読み込みのメーター（書き出したゲーム用）
        };

        /// @brief 画面に並べるステップ 1 つ分
        struct Step {
            std::string label;                           ///< 表示名（UTF-8）
            StartupPhase phase = StartupPhase::Prepare;  ///< 入る工程
            double estimateSeconds = 0.0;                ///< 前回の時間（記録が無ければ 0）
        };

        /// @brief エディタ用の画面に敷く、エンジンの既定の画像
        static constexpr const char* kDefaultImage = "Engine/Assets/Textures/Splash/DefaultSplash.jpg";

        /// @brief ロゴとメーターの字体のファイル（エディタ用の画面では割合に使う）
        static constexpr const char* kFontFile = "Engine/Assets/Font/Splash/Michroma-Regular.ttf";

        /// @brief エディタ用の画面に出すエンジンのロゴ（透過 PNG）
        static constexpr const char* kLogoImage = "Engine/Assets/Textures/Logo/CoreEngineLogo.png";

        /// @brief エディタ用の画面に敷く画像のパス
        /// @return プロジェクトの指定 → エンジンの既定の順で、ファイルがある方。どちらも無ければ空
        static std::filesystem::path ResolveImagePath();

        SplashScreen() = default;
        ~SplashScreen();

        SplashScreen(const SplashScreen&) = delete;
        SplashScreen& operator=(const SplashScreen&) = delete;

        /// @brief 描画のスレッドを立てて窓を出す（窓が出るまで戻らない）
        /// @param hInstance インスタンスハンドル
        /// @param style     画面の作り
        /// @param gameWindow ゲーム用の画面で覆う窓（この窓の中身と同じ範囲に出す。エディタ用では使わない）
        void Show(HINSTANCE hInstance, Style style, HWND gameWindow);

        /// @brief 並べるステップを決める（経過時間はここから数える）
        /// @param firstRun シェーダのコンパイルや画像の変換で長くなる起動なら true（警告を出す）
        void SetSteps(std::vector<Step> steps, bool firstRun);

        /// @brief まだ始まっていないステップの表示名を差し替える（UTF-8）
        void SetStepLabel(size_t index, const std::string& label);

        /// @brief index 番目のステップを始める（同じ番号で呼び直しても始めた時刻は変えない）
        void BeginStep(size_t index);

        /// @brief index 番目のステップが済んだ
        /// @param seconds かかった時間（秒）
        void EndStep(size_t index, double seconds);

        /// @brief 今のステップの細目（シェーダ名・画像名など。UTF-8。空文字で消える）
        void SetDetail(const std::string& detail);

        /// @brief 今のステップが報告している進み具合（0.0〜1.0）
        void SetStepProgress(float progress);

        /// @brief 全部のステップが済んだ
        void Finish();

        /// @brief メインの窓を出してよいか
        /// @details ゲーム用の画面は、読み込みが済んでもロゴが組み上がって暗くなり終わるまで false を返す
        bool IsReadyToLeave() const { return readyToLeave_.load(std::memory_order_acquire); }

        /// @brief メインの窓を出す直前に呼ぶ（エディタ用は閉じ、ゲーム用はメインの窓を黒で覆っておく）
        void HoldForMainWindow();

        /// @brief 覆っている黒を透かしてメインの窓を見せ、透けきったら窓を閉じる（終わるのを待たない）
        void FadeOut();

        /// @brief 窓を閉じて描画のスレッドを終える
        void Close();

        bool IsVisible() const { return thread_.joinable(); }

        /// @brief ゲーム用の画面を描けずに途中で閉じたか
        bool HasFailed() const { return hasFailed_.load(std::memory_order_acquire); }

    private:
        /// @brief 描画のスレッドが持つステップの状態
        struct StepState {
            std::wstring label;
            StartupPhase phase = StartupPhase::Prepare;
            double estimate = 0.0;
            double seconds = 0.0;
            bool done = false;
        };

        /// @brief 1 フレームを描くのに使う値（ロックの中で写し取る）
        struct Snapshot {
            std::vector<StepState> steps;
            size_t current = 0;
            bool finished = false;
            bool firstRun = false;
            double elapsed = 0.0;
            double stepSpent = 0.0;
            float stepProgress = 0.0f;
            std::wstring detail;
        };

        static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

        /// @brief 描画のスレッドの本体（窓を作り、閉じるまで描き続ける）
        void ThreadMain(std::promise<void> ready);

        /// @brief この窓に溜まったメッセージを処理する
        static void PumpMessages();

        void RegisterWindowClass();

        /// @brief エディタ用の窓・フォント・背景を作って窓を出す
        void CreateEditorWindow();

        /// @brief 閉じるまで、エディタ用の画面を描き続ける
        void RunEditorScreen();

        /// @brief ゲーム用の窓を、ゲームの窓の中身と同じ範囲に出す
        void CreateGameWindow();

        /// @brief 閉じるか透けきるまで、ロゴのアニメーションとメーターを描き続ける
        /// @return 描けなくなって途中でやめたら false
        bool RunGameScreen();

        /// @brief エディタ用の背景（画像・暗くする処理・ロゴ・パネルの地）を窓の大きさで 1 枚に組み立てる
        void BuildBackdrop();

        /// @brief 今の状態を写し取る
        Snapshot TakeSnapshot() const;

        /// @brief 全体の進み具合（0.0〜1.0）と残り時間（秒。出せなければ負）を出す
        void Estimate(const Snapshot& snapshot, float& progress, double& remain) const;

        /// @brief 裏の画面に組み立ててから一度に転送する（ちらつき防止）
        void Render(HDC targetDC);

        /// @brief エディタ用の画面（左の画像の上の文字と、右の起動ログ）を描く
        void DrawEditor(HDC dc, const Snapshot& snapshot, float progress, double remain, double time);

        void Repaint();
        void DestroyResources();

        int32_t S(int32_t value) const;
        int32_t S10(int32_t tenths) const;

        std::thread thread_;
        DWORD threadId_ = 0;
        std::atomic<bool> closing_{ false };
        std::atomic<bool> fadingOut_{ false };
        std::atomic<bool> readyToLeave_{ true };
        std::atomic<bool> hasFailed_{ false };
        HWND hwnd_ = nullptr;
        HINSTANCE hInstance_ = nullptr;
        Style style_ = Style::Editor;

        // 描画のスレッドだけが触る
        std::vector<uint32_t> backdropPixels_;
        HBITMAP backBuffer_ = nullptr;
        uint32_t* backBits_ = nullptr;
        HDC backDC_ = nullptr;
        HGDIOBJ backOld_ = nullptr;
        bool hasLogo_ = false;
        std::vector<HFONT> fonts_;
        bool isFontLoaded_ = false;
        float shownProgress_ = 0.0f;
        int32_t width_ = 0;
        int32_t height_ = 0;
        uint32_t dpi_ = 96;

        // Show で決めて以降は読むだけ
        std::wstring projectName_;
        std::wstring versionText_;
        std::wstring creditText_; ///< ゲーム用の画面の右下に出す、表示の要る技術の名前（無ければ空）
        std::filesystem::path imagePath_;
        std::filesystem::path logoPath_;
        std::filesystem::path fontFile_;
        RECT gameArea_{};         ///< ゲーム用の画面を出す範囲（画面全体の座標）
        std::chrono::steady_clock::time_point shownAt_{};

        // 起動の手順のスレッドが書き、描画のスレッドが読む
        mutable std::mutex mutex_;
        std::vector<StepState> steps_;
        size_t current_ = 0;
        bool finished_ = false;
        bool firstRun_ = false;
        float stepProgress_ = 0.0f;
        std::wstring detail_;
        std::chrono::steady_clock::time_point startedAt_{};
        std::chrono::steady_clock::time_point stepStartedAt_{};
        std::chrono::steady_clock::time_point finishedAt_{};
    };
}
