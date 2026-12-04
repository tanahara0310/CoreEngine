#pragma once

#include "App/ViewState.h"
#include "Capture/CaptureSession.h"
#include "Capture/EventTrack.h"
#include "Capture/FrameFilter.h"
#include "Capture/FrameSnapshot.h"
#include "Capture/PlotTrack.h"
#include "Capture/RangeAnalysis.h"
#include "Capture/RecordInfo.h"
#include "Capture/SourceInfoCache.h"
#include "Capture/UpdateTree.h"
#include "View/CompareView.h"
#include "View/FrameImageCache.h"
#include "View/FrameStripView.h"
#include "View/HeavyFramesView.h"
#include "View/LogView.h"
#include "View/TimelineView.h"
#include "View/UpdateTreeView.h"
#include "View/ZoneDetailPanel.h"
#include "View/ZoneStatsView.h"

#include <Windows.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

/// @file ProfilerApp.h
/// @brief 窓の中身（メニュー・接続の帯・フレームの帯・タブ）と、起動の引数・ファイルの選択・終わる前の確認

namespace CoreEngine::Profiler
{
    class ProfilerApp
    {
    public:
        /// @param arguments 起動の引数（exe の名前は含めない）。--connect [アドレス[:ポート]]・--open <ファイル>・.tracy のパス
        explicit ProfilerApp(const std::vector<std::wstring>& arguments);

        /// @brief ImGui のフレームの中で、窓の中身を描く
        void Frame();

        /// @brief フレームを描き終えてから呼ぶ。ファイルの選択の窓はここで開く
        void AfterFrame(HWND owner);

        /// @brief 窓の閉じるボタン。保存していない記録があれば確認を出す
        void RequestQuit();

        /// @brief 窓へ落とされたファイルを開く（path は UTF-8）
        void RequestOpen(const std::string& path);

        /// @brief 2 つ目に起動したプロファイラーから渡された引数を受ける
        /// @details --open はそのファイルを開く。--connect は記録が無いときだけつなぐ（記録があればそのまま見せる）
        void ApplyForwardedArguments(const std::vector<std::wstring>& arguments);

        bool ShouldQuit() const { return quit_; }

        /// @brief 窓の題（記録を開いていればファイル名を足す）
        std::wstring WindowTitle() const;

    private:
        /// @brief 保存していない記録を捨てる前に確認が要る操作
        enum class PendingAction
        {
            None,
            Connect,
            WaitForLaunch,
            OpenDialog,
            OpenPath,
            Quit,
        };

        /// @brief 起動の引数を読む。つなぐ先は connectAddress_ と connectPort_ へ入れる
        /// @param openPath 開くファイル（UTF-8）。無ければ空のまま
        /// @return --connect があれば true
        bool ParseArguments(const std::vector<std::wstring>& arguments, std::string& openPath);

        void Request(PendingAction action);
        void Run(PendingAction action);

        void DrawMenuBar();
        void DrawConnectionStrip();
        void DrawNotice();
        void DrawEmptyState();
        void DrawWaiting();
        void DrawConnectPopup();
        void DrawDiscardPopup();
        void HandleShortcuts();
        void DrawCapture();
        void DrawTimelineTab();

        /// @brief 記録を差し替えたときに、選んだものと見ている範囲を初めに戻す（目標は残す）
        void ResetView();

        /// @brief 最初に選ぶフレームと、受け取りの最中に最新のフレームを選び続けるのを決める
        void PrepareView(bool live);

        /// @brief 下の段のタブを切り替える
        void RequestTab(ViewTab tab);

        /// @brief 選んだ範囲と読み込み中の印から、数えるフレームの決まりを作る
        void UpdateFilter();

        /// @brief 数える範囲のまとめ・重いフレーム・記録の情報・診断を数え直す（範囲が変わったときと、受け取りの最中は一定の間隔で）
        void UpdateAnalysis(const tracy::Worker& worker, bool live, double now);

        /// @brief 記録の名前（開いたファイルの名前か「受け取った記録」）
        std::string RecordLabel() const;

        /// @brief 今の範囲の集計の Markdown
        std::string BuildReport() const;

        /// @brief Markdown を保存の窓で選んだ所へ書き、クリップボードへも写す
        void ExportMarkdown(HWND owner, const std::string& text, const std::wstring& defaultName, const wchar_t* title, const char* what);

        CaptureSession session_;
        ZoneStatsView statsView_;
        SourceInfoCache sources_;
        FrameSnapshot frames_;
        EventTrack events_;
        PlotTrack plots_;
        FrameImageCache images_;
        FrameFilter filter_;
        ViewState view_;
        FrameStripView frameStrip_;
        TimelineView timeline_;
        ZoneDetailPanel detail_;
        UpdateTree updateTree_;
        UpdateTreeView updateTreeView_;
        LogView logView_;
        HeavyFramesView heavyView_;
        CompareView compareView_;
        RangeAnalysis analysis_;
        std::vector<Diagnosis> diagnosis_;
        PlotSummary plotSummary_;
        RecordInfo recordInfo_;
        std::string analysisRange_;   ///< 数えた範囲の言葉
        bool analysisValid_ = false;
        uint64_t analysisVersion_ = 0;
        size_t analysisFirst_ = 0;
        size_t analysisLast_ = 0;
        double lastAnalysis_ = -1.0;
        uint64_t seenGeneration_ = 0;
        SessionSummary summary_;
        bool hasSummary_ = false;

        std::string connectAddress_ = "127.0.0.1";
        int connectPort_ = 8086;
        bool waitingForLaunch_ = false; ///< 「起動を待つ」で探している
        char addressBuffer_[128] = {};
        bool openConnectPopup_ = false;

        PendingAction pending_ = PendingAction::None;
        bool openDiscardPopup_ = false;
        std::string pendingPath_;

        std::filesystem::path documentation_; ///< エンジンのドキュメント（見つからなければ空）

        bool openDialogRequested_ = false;
        bool saveDialogRequested_ = false;
        bool openCompareRequested_ = false;
        bool reportRequested_ = false;
        bool compareReportRequested_ = false;
        bool quit_ = false;
    };
}
