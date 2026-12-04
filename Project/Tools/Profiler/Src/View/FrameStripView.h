#pragma once

#include "App/ViewState.h"
#include "Capture/FrameFilter.h"

#include <cstddef>

/// @file FrameStripView.h
/// @brief フレームの帯（数える範囲の行・記録の全体の細い帯・表示中の 300 フレームの棒）

namespace CoreEngine::Profiler
{
    class EventTrack;
    class FrameImageCache;

    class FrameStripView
    {
    public:
        /// @brief 帯を描き、クリック・ドラッグ・ホイールで選んだフレームと範囲と帯の位置を view へ書く
        /// @param live 受け取りの最中なら true（「最新へ」のボタンを出す）
        /// @param images 棒に重ねたときの吹き出しに出す画面写真
        void Draw(const FrameSnapshot& frames, const EventTrack& events, const FrameFilter& filter, ViewState& view, bool live, FrameImageCache& images);

    private:
        void DrawHeader(const FrameSnapshot& frames, ViewState& view, bool live);
        void DrawRangeRow(const FrameSnapshot& frames, const EventTrack& events, const FrameFilter& filter, ViewState& view);
        void DrawOverview(const FrameSnapshot& frames, const EventTrack& events, ViewState& view, float labelWidth);
        void DrawBars(const FrameSnapshot& frames, const EventTrack& events, ViewState& view, float labelWidth);

        /// @brief 帯に重ねる範囲（ドラッグの途中ならその範囲）。範囲が無ければ false
        bool ShownRange(const ViewState& view, size_t complete, size_t& first, size_t& last) const;

        bool barsDragging_ = false;     ///< 棒の上でドラッグして範囲を選んでいる
        bool overviewDragging_ = false; ///< 全体の帯の上で Shift＋ドラッグして範囲を選んでいる
        size_t dragAnchor_ = 0;         ///< ドラッグを始めたフレーム
        size_t dragCurrent_ = 0;        ///< ドラッグの今のフレーム
        float dragStartX_ = 0.0f;
        bool barsPressed_ = false;      ///< 棒の上で押した（離したときにクリックかドラッグかを決める）
        FrameImageCache* images_ = nullptr; ///< Draw の間だけ指す
    };
}
