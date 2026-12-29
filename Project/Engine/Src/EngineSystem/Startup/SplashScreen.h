#pragma once
#include <Windows.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <future>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "StartupSequence.h"

namespace CoreEngine
{
    /// @brief 起動中に出すローディング画面（GDI 描画）
    /// @details 窓は専用のスレッドが作って描き続けるので、起動のステップが重い間も止まらない。
    ///          エディタは工程ごとに畳んだ起動ログ、書き出したゲームは題名と 4 つの段階を出す。
    class SplashScreen {
    public:
        /// @brief 画面の作り
        enum class Style {
            Editor, ///< 左に画像とロゴ、右に工程で畳んだ起動ログ（エディタ用）
            Game,   ///< 暗くした画像の上に題名と 4 つの段階の点（書き出したゲーム用）
        };

        /// @brief 画面に並べるステップ 1 つ分
        struct Step {
            std::string label;                           ///< 表示名（UTF-8）
            StartupPhase phase = StartupPhase::Prepare;  ///< 入る工程
            double estimateSeconds = 0.0;                ///< 前回の時間（記録が無ければ 0）
        };

        /// @brief 書き出したゲームの画面に使う字体の組（字体のファイルはエンジンに同梱する）
        struct Font {
            const char* id;                    ///< Project.json の splashFont に書く名前
            const char* label;                 ///< 設定の欄に出す名前（UTF-8）
            std::array<const char*, 3> files;  ///< kFontFolder に置いたファイル（使わない枠は nullptr）
            const wchar_t* regularFace;        ///< 本文の字体の名前
            int32_t regularWeight;
            const wchar_t* boldFace;           ///< 題名と太字の字体の名前
            int32_t boldWeight;
            const wchar_t* latinFace;          ///< 英字だけの題名と割合に使う字体（nullptr なら本文と同じ字体）
            int32_t titleSize;                 ///< 題名の字の大きさ（96 DPI のときの 0.1px 単位）
            int32_t latinTitleSize;            ///< latinFace で描く題名の字の大きさ
            int32_t titleSpacing;              ///< 題名の字の間（96 DPI のときの px）
        };

        /// @brief エンジンの既定の画像
        static constexpr const char* kDefaultImage = "Engine/Assets/Textures/Splash/DefaultSplash.jpg";

        /// @brief ローディング画面の字体のファイルを置くフォルダ
        static constexpr const char* kFontFolder = "Engine/Assets/Font/Splash";

        /// @brief エディタ用の画面の割合に使う字体のファイル（エンジンのロゴと同じ字体）
        static constexpr const char* kNumberFontFile = "Michroma-Regular.ttf";

        /// @brief エディタ用の画面に出すエンジンのロゴ（透過 PNG）
        static constexpr const char* kLogoImage = "Engine/Assets/Textures/Logo/CoreEngineLogo.png";

        /// @brief 背景に敷く画像のパス
        /// @return プロジェクトの指定 → エンジンの既定の順で、ファイルがある方。どちらも無ければ空
        static std::filesystem::path ResolveImagePath();

        /// @brief 書き出したゲームの画面で選べる字体（先頭が既定）
        static std::span<const Font> GetFonts();

        /// @brief プロジェクト設定で選んだ字体（空や知らない名前なら既定）
        static const Font& ResolveFont();

        /// @brief 字体が使うファイルのパス
        static std::vector<std::filesystem::path> ResolveFontFiles(const Font& font);

        SplashScreen() = default;
        ~SplashScreen();

        SplashScreen(const SplashScreen&) = delete;
        SplashScreen& operator=(const SplashScreen&) = delete;

        /// @brief 描画のスレッドを立てて窓を出す（窓が出るまで戻らない）
        /// @param hInstance インスタンスハンドル
        /// @param style     画面の作り
        /// @note プロジェクト名・題名・ヒントはプロジェクト設定から読む
        void Show(HINSTANCE hInstance, Style style);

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

        /// @brief 窓を閉じて描画のスレッドを終える
        void Close();

        bool IsVisible() const { return thread_.joinable(); }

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

        /// @brief 窓・フォント・背景を作って窓を出す（描画のスレッドで呼ぶ）
        void CreateSplashWindow();

        /// @brief 背景（画像・暗くする処理・ロゴ・パネルの地）を窓の大きさで 1 枚に組み立てる
        void BuildBackdrop();

        /// @brief 今の状態を写し取る
        Snapshot TakeSnapshot() const;

        /// @brief 全体の進み具合（0.0〜1.0）と残り時間（秒。出せなければ負）を出す
        void Estimate(const Snapshot& snapshot, float& progress, double& remain) const;

        /// @brief 裏の画面に組み立ててから一度に転送する（ちらつき防止）
        void Render(HDC targetDC);

        /// @brief エディタ用の画面（左の画像の上の文字と、右の起動ログ）を描く
        void DrawEditor(HDC dc, const Snapshot& snapshot, float progress, double remain, double time);

        /// @brief ゲーム用の画面（題名・初回の知らせ・4 つの段階・ヒント）を描く
        void DrawGame(HDC dc, const Snapshot& snapshot, float progress, double time);

        /// @brief 裏の画面の矩形に色を重ねる
        void BlendRect(RECT rect, COLORREF color, float alpha);

        /// @brief 裏の画面に縁取りつきの丸を描く（縁はなめらかにする）
        void DrawDot(float centerX, float centerY, float radius, float ring, COLORREF ringColor, COLORREF fillColor, float alpha);

        /// @brief fontFiles_ をこのプロセスだけで使える字体として読み込む
        /// @return 全部読めたら true
        bool LoadFontFiles();

        void Repaint();
        void DestroyResources();

        int32_t S(int32_t value) const;
        int32_t S10(int32_t tenths) const;

        std::thread thread_;
        DWORD threadId_ = 0;
        std::atomic<bool> closing_{ false };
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
        std::vector<std::filesystem::path> loadedFontFiles_;
        int32_t titleSpacing_ = 0;
        float shownProgress_ = 0.0f;
        int32_t width_ = 0;
        int32_t height_ = 0;
        uint32_t dpi_ = 96;

        // Show で決めて以降は読むだけ
        std::wstring projectName_;
        std::wstring versionText_;
        std::wstring titleText_;
        std::wstring subtitleText_;
        std::wstring tipText_;
        std::wstring creditText_; ///< ゲームの右上に出す、表示の要る技術の名前（無ければ空）
        std::filesystem::path imagePath_;
        std::filesystem::path logoPath_;
        std::vector<std::filesystem::path> fontFiles_;
        const Font* gameFont_ = nullptr;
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
