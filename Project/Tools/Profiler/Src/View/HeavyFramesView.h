#pragma once

#include "App/ViewState.h"
#include "Capture/FrameFilter.h"
#include "Capture/RangeAnalysis.h"

#include <cstddef>
#include <string>
#include <vector>

/// @file HeavyFramesView.h
/// @brief 重いフレームの一覧（数える範囲の中の長いフレーム）と、フレームの帯の下の診断の帯

namespace CoreEngine::Profiler
{
    class FrameImageCache;
    class FrameSnapshot;

    class HeavyFramesView
    {
    public:
        /// @brief 一覧を描く。行を押すとそのフレームを選び、2 回押すとタイムラインのタブへ移る
        /// @param rangeText 数えた範囲の言葉
        /// @param images 写真の列に出す画面写真（写真のある記録だけ列を出す）
        void Draw(const RangeAnalysis& analysis, const FrameSnapshot& frames, const std::string& rangeText, ViewState& view, FrameImageCache& images);

    private:
        void SortRows(const RangeAnalysis& analysis);

        std::vector<size_t> order_; ///< analysis.heavy の番号を、選んだ列の順に並べたもの
        int sortColumn_ = 3;        ///< 並べている列（既定は時間）
        bool sortAscending_ = false;
    };

    /// @brief 診断の帯（1 行に並べる。項目に乗せると説明を出す）。項目が無ければ何も描かない
    void DrawDiagnosisBand(const std::vector<Diagnosis>& items);
}
