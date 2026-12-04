#include "Capture/PlotTrack.h"

#include "Capture/TracyAccess.h"
#include "Text/TextFormat.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace CoreEngine::Profiler
{
    namespace
    {
        constexpr std::string_view kGroupSeparator = ": ";

        /// @brief 範囲の中の点の値の中央値（点が無ければ空）
        std::optional<double> MedianBetween(const PlotSeries& series, int64_t begin, int64_t end)
        {
            std::vector<int64_t> values;
            for (size_t i = series.LowerBound(begin); i < series.points.size() && series.points[i].time < end; ++i) {
                values.push_back(std::llround(series.points[i].value));
            }
            if (values.empty()) {
                return std::nullopt;
            }
            std::sort(values.begin(), values.end());
            return Percentile(values, 0, 0.5);
        }
    }

    std::optional<double> PlotSeries::ValueAt(int64_t time) const
    {
        const auto it = std::upper_bound(points.begin(), points.end(), time,
            [](int64_t value, const PlotPoint& point) { return value < point.time; });
        if (it == points.begin()) {
            return std::nullopt;
        }
        return std::prev(it)->value;
    }

    size_t PlotSeries::LowerBound(int64_t time) const
    {
        const auto it = std::lower_bound(points.begin(), points.end(), time,
            [](const PlotPoint& point, int64_t value) { return point.time < value; });
        return static_cast<size_t>(it - points.begin());
    }

    void PlotTrack::Reset()
    {
        series_.clear();
        sources_.clear();
        ++version_;
    }

    void PlotTrack::Update(const tracy::Worker& worker)
    {
        const auto& plots = worker.GetPlots();
        bool changed = false;
        for (size_t p = 0; p < plots.size(); ++p) {
            const tracy::PlotData* plot = plots[p];
            if (plot->type != tracy::PlotType::User && plot->type != tracy::PlotType::SysTime) {
                continue;
            }
            auto source = std::find_if(sources_.begin(), sources_.end(), [&](const Source& s) { return s.plot == plot; });
            if (source == sources_.end()) {
                PlotSeries series;
                series.name = plot->type == tracy::PlotType::SysTime ? std::string("CPU: 使用率（%）") : std::string(worker.GetString(plot->name));
                const size_t separator = series.name.find(kGroupSeparator);
                if (separator != std::string::npos) {
                    series.group = series.name.substr(0, separator);
                    series.label = series.name.substr(separator + kGroupSeparator.size());
                } else {
                    series.label = series.name;
                }
                series.bytes = plot->format == tracy::PlotValueFormatting::Memory;
                series_.push_back(std::move(series));
                sources_.push_back(Source{ plot, 0, series_.size() - 1 });
                source = std::prev(sources_.end());
                changed = true;
            }

            PlotSeries& series = series_[source->series];
            const size_t count = plot->data.size();
            if (count < source->copied) {
                series.points.clear();
                source->copied = 0;
            }
            if (count == source->copied) {
                continue;
            }
            bool sorted = true;
            for (size_t i = source->copied; i < count; ++i) {
                const tracy::PlotItem& item = plot->data[i];
                const PlotPoint point{ item.time.Val(), item.val };
                if (!series.points.empty() && point.time < series.points.back().time) {
                    sorted = false;
                }
                if (series.points.empty() && source->copied == 0 && i == 0) {
                    series.min = point.value;
                    series.max = point.value;
                }
                series.min = std::min(series.min, point.value);
                series.max = std::max(series.max, point.value);
                series.points.push_back(point);
            }
            if (!sorted) {
                std::stable_sort(series.points.begin(), series.points.end(),
                    [](const PlotPoint& a, const PlotPoint& b) { return a.time < b.time; });
            }
            source->copied = count;
            changed = true;
        }
        if (changed) {
            std::vector<size_t> order(series_.size());
            for (size_t i = 0; i < order.size(); ++i) {
                order[i] = i;
            }
            std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return series_[a].name < series_[b].name; });
            bool same = true;
            for (size_t i = 0; i < order.size(); ++i) {
                same = same && order[i] == i;
            }
            if (!same) {
                std::vector<PlotSeries> sortedSeries;
                std::vector<size_t> position(series_.size());
                sortedSeries.reserve(series_.size());
                for (size_t i = 0; i < order.size(); ++i) {
                    position[order[i]] = i;
                    sortedSeries.push_back(std::move(series_[order[i]]));
                }
                series_ = std::move(sortedSeries);
                for (Source& s : sources_) {
                    s.series = position[s.series];
                }
            }
            ++version_;
        }
    }

    const PlotSeries* PlotTrack::Find(std::string_view name) const
    {
        for (const PlotSeries& series : series_) {
            if (series.name == name) {
                return &series;
            }
        }
        return nullptr;
    }

    PlotSummary SummarizePlots(const PlotTrack& plots, const FrameSnapshot& frames, const FrameFilter& filter)
    {
        PlotSummary summary;
        const size_t last = std::min(filter.last, frames.Count());
        if (filter.first >= last) {
            return summary;
        }
        if (const PlotSeries* foreground = plots.Find(PlotNames::kForeground); foreground && !foreground->points.empty()) {
            summary.hasForeground = true;
            for (size_t i = filter.first; i < last; ++i) {
                if (!filter.Counts(i)) {
                    continue;
                }
                const FrameTime& frame = frames.At(i);
                const size_t index = foreground->LowerBound(frame.begin);
                if (index >= foreground->points.size() || foreground->points[index].time >= frame.end) {
                    continue;
                }
                ++summary.sampledFrames;
                if (foreground->points[index].value != 0.0) {
                    ++summary.foregroundFrames;
                }
            }
        }

        const int64_t begin = frames.At(filter.first).begin;
        const int64_t end = frames.At(last - 1).end;
        if (const PlotSeries* core = plots.Find(PlotNames::kCoreClock)) {
            if (const std::optional<double> median = MedianBetween(*core, begin, end)) {
                summary.hasCoreClock = true;
                summary.coreClockMedian = *median;
            }
        }
        if (const PlotSeries* memory = plots.Find(PlotNames::kMemoryClock)) {
            if (const std::optional<double> median = MedianBetween(*memory, begin, end)) {
                summary.hasMemoryClock = true;
                summary.memoryClockMedian = *median;
                std::optional<double> previous = memory->ValueAt(begin - 1);
                bool first = !previous.has_value();
                if (previous) {
                    summary.memoryClockMin = *previous;
                    summary.memoryClockMax = *previous;
                }
                for (size_t i = memory->LowerBound(begin); i < memory->points.size() && memory->points[i].time < end; ++i) {
                    const double value = memory->points[i].value;
                    summary.memoryClockMin = first ? value : std::min(summary.memoryClockMin, value);
                    summary.memoryClockMax = first ? value : std::max(summary.memoryClockMax, value);
                    first = false;
                    if (previous && *previous != value) {
                        ++summary.memoryClockChanges;
                    }
                    previous = value;
                }
            }
        }
        return summary;
    }

    std::string FormatPlotValue(const PlotSeries& series, double value)
    {
        if (series.bytes) {
            const double magnitude = std::abs(value);
            if (magnitude >= 1024.0 * 1024.0 * 1024.0) {
                return std::format("{:.2f} GB", value / (1024.0 * 1024.0 * 1024.0));
            }
            if (magnitude >= 1024.0 * 1024.0) {
                return std::format("{:.1f} MB", value / (1024.0 * 1024.0));
            }
            if (magnitude >= 1024.0) {
                return std::format("{:.1f} KB", value / 1024.0);
            }
            return std::format("{:.0f} B", value);
        }
        if (value == std::floor(value) && std::abs(value) < 1e15) {
            return Text::FormatCount(static_cast<uint64_t>(std::llabs(std::llround(value)))).insert(0, value < 0 ? "-" : "");
        }
        return std::format("{:.2f}", value);
    }
}
