#pragma once

#include "Capture/FrameFilter.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tracy
{
    class Worker;
}

/// @file PlotTrack.h
/// @brief エンジンが送ったグラフの行（GPU のクロック・VRAM・描画の数など）を写し、範囲の中の値をまとめる

namespace CoreEngine::Profiler
{
    /// @brief エンジンが送るグラフの行の名前
    namespace PlotNames
    {
        inline constexpr std::string_view kForeground = "窓: 前面";
        inline constexpr std::string_view kCoreClock = "GPU: コアのクロック（MHz）";
        inline constexpr std::string_view kMemoryClock = "GPU: メモリのクロック（MHz）";
    }

    /// @brief グラフの点 1 つ（時刻はナノ秒）
    struct PlotPoint
    {
        int64_t time = 0;
        double value = 0.0;
    };

    /// @brief グラフの行 1 本
    struct PlotSeries
    {
        std::string name;  ///< 「群: 名前」の全部
        std::string group; ///< 「群: 名前」の群（無ければ空）
        std::string label; ///< 「群: 名前」の名前
        bool bytes = false; ///< 値がバイトの数か
        std::vector<PlotPoint> points;
        double min = 0.0;
        double max = 0.0;

        /// @brief time を含めてそれより前の最後の値（無ければ空）
        std::optional<double> ValueAt(int64_t time) const;

        /// @brief time 以降の最初の点の番号
        size_t LowerBound(int64_t time) const;
    };

    /// @brief 範囲の中のグラフの行の値のまとめ
    struct PlotSummary
    {
        bool hasForeground = false;  ///< 「窓: 前面」の行があるか
        size_t foregroundFrames = 0; ///< 前面だったフレームの数
        size_t sampledFrames = 0;    ///< 前面かどうかの値があったフレームの数
        bool hasCoreClock = false;
        bool hasMemoryClock = false;
        double coreClockMedian = 0.0;
        double memoryClockMedian = 0.0;
        double memoryClockMin = 0.0;
        double memoryClockMax = 0.0;
        int memoryClockChanges = 0; ///< 範囲の中でメモリのクロックが変わった回数

        size_t BackgroundFrames() const { return sampledFrames - foregroundFrames; }
        double ForegroundShare() const { return sampledFrames > 0 ? static_cast<double>(foregroundFrames) / static_cast<double>(sampledFrames) : 0.0; }
    };

    class PlotTrack
    {
    public:
        /// @brief 写した中身を捨てる（記録を差し替えたとき）
        void Reset();

        /// @brief 鍵をかけた受け取り役から、増えた点を写す
        void Update(const tracy::Worker& worker);

        /// @brief 名前の順のグラフの行
        const std::vector<PlotSeries>& Series() const { return series_; }

        /// @brief 名前でグラフの行を引く（無ければ nullptr）
        const PlotSeries* Find(std::string_view name) const;

        /// @brief 点が増えるか行が増えると増える
        uint64_t Version() const { return version_; }

    private:
        struct Source
        {
            const void* plot = nullptr; ///< 受け取り役のグラフ（同じ物か見分けるだけに使う）
            size_t copied = 0;          ///< 写した点の数
            size_t series = 0;          ///< series_ の番号
        };

        std::vector<PlotSeries> series_;
        std::vector<Source> sources_;
        uint64_t version_ = 0;
    };

    /// @brief 数える範囲のフレームについて、前面だった割合・GPU のクロックの中央値・メモリのクロックの切り替わりをまとめる
    PlotSummary SummarizePlots(const PlotTrack& plots, const FrameSnapshot& frames, const FrameFilter& filter);

    /// @brief グラフの値の文（バイトの数は KB・MB・GB に、ほかは桁に合わせた数に）
    std::string FormatPlotValue(const PlotSeries& series, double value);
}
