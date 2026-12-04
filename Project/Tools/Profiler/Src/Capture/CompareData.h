#pragma once

#include "Capture/PlotTrack.h"
#include "Capture/RangeAnalysis.h"
#include "Capture/RecordInfo.h"
#include "Capture/ZoneStats.h"

#include <cmath>
#include <string>
#include <vector>

/// @file CompareData.h
/// @brief 2 つの記録を、区間の名前で突き合わせて比べる

namespace CoreEngine::Profiler
{
    class SourceInfoCache;

    /// @brief 比べる記録の片方（受け取り役の物を指さないので、受け取り役を捨てた後も使える）
    struct CompareSide
    {
        bool valid = false;
        std::string label;         ///< ファイル名か「今の記録」
        RecordInfo info;
        std::string rangeText;
        FrameSummary summary;
        PlotSummary plots;            ///< GPU のクロックと前面だった割合
        std::vector<ZoneStatRow> cpu; ///< 名前でまとめた行
        std::vector<ZoneStatRow> gpu;
    };

    /// @brief 区間の名前 1 つの比べ（時間は 1 フレームあたりのナノ秒）
    struct CompareRow
    {
        std::string name;
        bool gpu = false;
        ZoneKind kind = ZoneKind::Other;
        bool hasBefore = false;
        bool hasAfter = false;
        double beforeMedian = 0.0;
        double afterMedian = 0.0;
        double beforeMean = 0.0;
        double afterMean = 0.0;

        double DiffMean() const { return afterMean - beforeMean; }

        /// @brief 前の平均に対する差の割合（%）。前に無ければ NaN
        double DiffPercent() const { return beforeMean > 0.0 ? (afterMean - beforeMean) / beforeMean * 100.0 : std::nan(""); }
    };

    /// @brief 鍵をかけた受け取り役から、比べる片方を数える（範囲のまとめと、名前でまとめた区間の数）
    void BuildCompareSide(const tracy::Worker& worker, FrameSnapshot& frames, SourceInfoCache& sources, const EventTrack& events,
        const PlotTrack& plots, const FrameFilter& filter, CompareSide& side);

    /// @brief 名前で突き合わせた行を、平均の差の大きい順に並べて返す（CPU と GPU は別の行）
    std::vector<CompareRow> CompareZones(const CompareSide& before, const CompareSide& after);

    /// @brief 2 つの記録の条件の違いの文（記録の情報・GPU のクロック・エディタが背面だったフレーム）
    std::vector<std::string> CompareConditions(const CompareSide& before, const CompareSide& after);

    /// @brief クロックの中央値の違いを条件の違いと見なす割合
    inline constexpr double kCoreClockTolerance = 0.05;
    inline constexpr double kMemoryClockTolerance = 0.01;

    /// @brief 比べるときに出しておく注意
    inline constexpr const char* kThermalNote = "続けて測ると熱で遅くなる（2026-11-12 に 30%）。冷ましてから交互に測る";
}
