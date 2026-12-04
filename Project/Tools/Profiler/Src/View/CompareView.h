#pragma once

#include "Capture/CaptureSession.h"
#include "Capture/CompareData.h"
#include "Capture/PlotTrack.h"
#include "Capture/EventTrack.h"
#include "Capture/FrameSnapshot.h"
#include "Capture/SourceInfoCache.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace tracy
{
    class Worker;
}

/// @file CompareView.h
/// @brief 比べるタブ：2 つ目の記録（ファイルだけ）を開き、今の記録と区間の名前で突き合わせて並べる

namespace CoreEngine::Profiler
{
    class CompareView
    {
    public:
        /// @brief 比べる記録を裏で読み込み始める（path は UTF-8）
        void Open(const std::string& path);

        /// @brief 比べる記録を閉じる
        void Close();

        /// @brief 比べる記録を読み込んでいる（この間は今の記録を開けない）
        bool IsLoading() const { return session_ && session_->IsBusy(); }

        /// @brief 比べる記録を数え終えた
        bool HasRecord() const { return other_.valid; }

        /// @brief 前と後の両方を数え終えた
        bool IsReady() const { return other_.valid && current_.valid; }

        /// @brief 毎フレーム呼ぶ。読み込みの終わりを見て、比べる記録を数える（範囲を変えたら数え直す）
        void Update();

        /// @brief 鍵をかけた受け取り役から、今の記録の側を数える（範囲が変わったときと、受け取りの最中は一定の間隔で）
        /// @param label 記録のファイル名か「受け取った記録」
        void UpdateCurrent(const tracy::Worker& worker, FrameSnapshot& frames, SourceInfoCache& sources, const EventTrack& events,
            const PlotTrack& plots, const FrameFilter& filter, const std::string& label, bool live, double now);

        /// @brief タブの中身を描く
        /// @param openRequested 「比べる記録を開く…」を押したら true にする
        /// @param exportRequested 「書き出す…」を押したら true にする
        void Draw(bool& openRequested, bool& exportRequested);

        /// @brief 比べた結果の Markdown
        std::string Markdown() const;

        /// @brief 比べる記録のファイル名（書き出しの既定の名前に使う）
        const std::string& FileName() const { return fileName_; }

    private:
        const CompareSide& Before() const { return otherIsBefore_ ? other_ : current_; }
        const CompareSide& After() const { return otherIsBefore_ ? current_ : other_; }

        void DrawHeader(bool& exportRequested);
        void DrawRangeControls();
        void DrawFrameTable();
        void DrawZoneTable(float height);

        std::unique_ptr<CaptureSession> session_; ///< 比べる記録（開いていなければ空）
        FrameSnapshot frames_;
        EventTrack events_;
        SourceInfoCache sources_;
        PlotTrack plots_;
        uint64_t seenGeneration_ = 0;
        bool copied_ = false;
        std::string fileName_;

        int rangeMode_ = 1;          ///< 0 = 全体・1 = 読み込みの後から全部・2 = 秒で選ぶ
        float fromSeconds_ = 0.0f;
        float toSeconds_ = 0.0f;
        bool includeLoading_ = false;
        bool otherDirty_ = true;

        CompareSide other_;
        CompareSide current_;
        bool currentCounted_ = false;
        uint64_t currentVersion_ = 0;
        size_t currentFirst_ = 0;
        size_t currentLast_ = 0;
        double lastCurrentCount_ = -1.0;

        bool otherIsBefore_ = true;  ///< 比べる記録を「前」にする
        std::vector<CompareRow> rows_;
        bool rowsDirty_ = true;
        int show_ = 0;               ///< 0 = CPU と GPU・1 = CPU・2 = GPU
        char nameFilter_[128] = {};
        std::vector<const CompareRow*> visible_;
    };
}
