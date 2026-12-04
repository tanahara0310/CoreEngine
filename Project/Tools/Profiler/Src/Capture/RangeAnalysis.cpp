#include "Capture/RangeAnalysis.h"

#include "Capture/EventTrack.h"
#include "Capture/RecordInfo.h"
#include "Capture/SourceInfoCache.h"
#include "Capture/TracyAccess.h"
#include "Text/TextFormat.h"
#include "TracyWorker.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <unordered_map>

namespace CoreEngine::Profiler
{
    namespace
    {
        /// @brief [begin, end) に始まるメインスレッドの区間の、自分だけの時間を場所ごとに足す。待ちの区間とその中は数えない
        void CollectSelfTimes(const tracy::Worker& worker, SourceInfoCache& sources, const tracy::Vector<tracy::short_ptr<tracy::ZoneEvent>>& events,
            int64_t begin, int64_t end, int depth, std::unordered_map<int16_t, int64_t>& self)
        {
            for (size_t i = Access::FirstEndingAfter(worker, events, begin); i < events.size(); ++i) {
                const tracy::ZoneEvent& zone = Access::At(events, i);
                const int64_t start = zone.Start();
                if (start >= end) {
                    break;
                }
                if (sources.Get(worker, zone.SrcLoc()).kind == ZoneKind::Wait) {
                    continue;
                }
                int64_t children = 0;
                if (zone.HasChildren()) {
                    const auto& list = worker.GetZoneChildren(zone.Child());
                    for (size_t c = 0; c < list.size(); ++c) {
                        const tracy::ZoneEvent& child = Access::At(list, c);
                        children += worker.GetZoneEnd(child) - child.Start();
                    }
                    if (depth < Access::kMaxSearchDepth) {
                        CollectSelfTimes(worker, sources, list, begin, end, depth + 1, self);
                    }
                }
                if (start >= begin) {
                    self[zone.SrcLoc()] += worker.GetZoneEnd(zone) - start - children;
                }
            }
        }

        /// @brief 時刻の順の GPU のいちばん外の区間を、[begin, end) に始まる物だけ辿る
        template<class Func>
        void ForEachTopGpu(const tracy::Worker& worker, int64_t begin, int64_t end, Func&& func)
        {
            for (const tracy::GpuCtxData* context : worker.GetGpuData()) {
                for (const auto& entry : context->threadData) {
                    const auto& events = entry.second.timeline;
                    for (size_t i = Access::FirstGpuEndingAfter(events, begin); i < events.size(); ++i) {
                        const tracy::GpuEvent& event = Access::At(events, i);
                        const int64_t start = event.GpuStart();
                        if (start < 0 || event.GpuEnd() < 0) {
                            continue;
                        }
                        if (start >= end) {
                            break;
                        }
                        if (start >= begin) {
                            func(event);
                        }
                    }
                }
            }
        }

        void FillHeavyFrame(const tracy::Worker& worker, const FrameSnapshot& frames, SourceInfoCache& sources, const EventTrack& events,
            HeavyFrame& heavy)
        {
            const FrameTime& frame = frames.At(heavy.frame);
            heavy.number = frames.Number(heavy.frame);
            heavy.time = frame.begin - worker.GetFirstTime();
            heavy.duration = frame.Duration();
            heavy.wait = frame.wait;

            if (const tracy::ThreadData* main = frames.MainThread()) {
                std::unordered_map<int16_t, int64_t> self;
                CollectSelfTimes(worker, sources, main->timeline, frame.begin, frame.end, 0, self);
                int16_t longest = 0;
                for (const auto& [srcloc, time] : self) {
                    if (time > heavy.zoneSelf) {
                        heavy.zoneSelf = time;
                        longest = srcloc;
                    }
                }
                if (heavy.zoneSelf > 0) {
                    heavy.zone = sources.Get(worker, longest).name;
                }
            }

            ForEachTopGpu(worker, frame.begin, frame.end, [&](const tracy::GpuEvent& event) {
                const int64_t time = event.GpuEnd() - event.GpuStart();
                if (time > heavy.gpuTime) {
                    heavy.gpuTime = time;
                    heavy.gpuPass = sources.Get(worker, event.SrcLoc()).name;
                }
            });

            const auto [first, last] = events.Between(frame.begin, frame.end);
            for (size_t i = first; i < last; ++i) {
                const ProfileEvent& event = events.Events()[i];
                heavy.events.push_back(event.group + ": " + event.text);
            }
        }
    }

    void AnalyzeRange(const tracy::Worker& worker, FrameSnapshot& frames, SourceInfoCache& sources, const EventTrack& events,
        const FrameFilter& filter, size_t heavyLimit, RangeAnalysis& out)
    {
        out = RangeAnalysis{};
        FrameSummary& summary = out.summary;
        frames.UpdateWaits(worker, sources, filter.first, filter.last);

        std::vector<int64_t> durations;
        std::vector<int64_t> works;
        std::vector<int64_t> waits;
        std::vector<size_t> counted;
        int64_t totalDuration = 0;
        int64_t totalWaitDuration = 0;
        int64_t totalWait = 0;
        for (size_t i = filter.first; i < filter.last && i < frames.Count(); ++i) {
            if (!filter.Counts(i)) {
                continue;
            }
            const FrameTime& frame = frames.At(i);
            const int64_t duration = frame.Duration();
            counted.push_back(i);
            durations.push_back(duration);
            totalDuration += duration;
            if (duration > summary.max) {
                summary.max = duration;
                summary.maxFrame = i;
            }
            if (frame.wait >= 0) {
                works.push_back(frame.Work());
                waits.push_back(frame.wait);
                totalWait += frame.wait;
                totalWaitDuration += duration;
            }
        }
        summary.counted = durations.size();
        if (summary.counted == 0) {
            return;
        }
        summary.maxFrameNumber = frames.Number(summary.maxFrame);
        summary.mean = static_cast<double>(totalDuration) / static_cast<double>(summary.counted);
        std::sort(durations.begin(), durations.end());
        summary.median = Percentile(durations, 0, 0.5);
        summary.p99 = Percentile(durations, 0, 0.99);
        summary.waitFrames = waits.size();
        if (!waits.empty()) {
            std::sort(works.begin(), works.end());
            std::sort(waits.begin(), waits.end());
            summary.workMedian = Percentile(works, 0, 0.5);
            summary.waitMedian = Percentile(waits, 0, 0.5);
            summary.waitShare = totalWaitDuration > 0 ? static_cast<double>(totalWait) / static_cast<double>(totalWaitDuration) : 0.0;
        }

        summary.spikeThreshold = std::max(summary.median * kSpikeRatio, static_cast<double>(kSpikeMinNs));
        for (const size_t i : counted) {
            const int64_t duration = frames.At(i).Duration();
            if (static_cast<double>(duration) > summary.spikeThreshold) {
                ++summary.spikes;
                summary.spikeMax = std::max(summary.spikeMax, duration);
            }
        }

        if (filter.last > filter.first) {
            int64_t gpuTotal = 0;
            ForEachTopGpu(worker, frames.At(filter.first).begin, frames.At(filter.last - 1).end, [&](const tracy::GpuEvent& event) {
                const size_t frame = FrameContaining(frames, event.GpuStart());
                if (frame != kNoFrame && filter.Counts(frame)) {
                    gpuTotal += event.GpuEnd() - event.GpuStart();
                    summary.hasGpu = true;
                }
            });
            summary.gpuPerFrame = static_cast<double>(gpuTotal) / static_cast<double>(summary.counted);
        }

        std::stable_sort(counted.begin(), counted.end(), [&](size_t a, size_t b) {
            return frames.At(a).Duration() > frames.At(b).Duration();
        });
        counted.resize(std::min(counted.size(), heavyLimit));
        out.heavy.resize(counted.size());
        for (size_t k = 0; k < counted.size(); ++k) {
            out.heavy[k].frame = counted[k];
            FillHeavyFrame(worker, frames, sources, events, out.heavy[k]);
        }
    }

    std::vector<Diagnosis> Diagnose(const FrameSummary& summary, const FrameFilter& filter, const RecordInfo& info, const PlotSummary& plots)
    {
        std::vector<Diagnosis> out;
        if (summary.waitFrames > 0 && summary.workMedian > 0.0 && summary.waitMedian > summary.workMedian) {
            out.push_back(Diagnosis{ DiagnosisLevel::Warning,
                std::format("GPU が重い：待ちが仕事の {:.1f} 倍", summary.waitMedian / summary.workMedian),
                std::format("メインスレッドの待ちの中央値 {} ms が、仕事の中央値 {} ms より長いフレームの並びです。CPU の処理を速くしてもフレームは縮みません。GPU のパスを見てください。",
                    Text::FormatMs(summary.waitMedian), Text::FormatMs(summary.workMedian)) });
        }
        if (plots.hasForeground && plots.BackgroundFrames() > 0) {
            out.push_back(Diagnosis{ DiagnosisLevel::Warning,
                std::format("エディタが背面だった時間がある（{} フレーム）", Text::FormatCount(plots.BackgroundFrames())),
                std::format("数えるフレームのうち {} フレーム（{:.0f} %）は、エディタの窓が前面ではありませんでした。背面のエディタは CPU が最大 3 倍遅く出ます。タイムラインのグラフの行「窓: 前面」で、いつ背面だったかを見られます。",
                    Text::FormatCount(plots.BackgroundFrames()), (1.0 - plots.ForegroundShare()) * 100.0) });
        } else if (!plots.hasForeground && summary.counted > 0) {
            out.push_back(Diagnosis{ DiagnosisLevel::Note, "前面かどうかは分からない記録",
                "この記録には、エディタが前面だったかの印がありません。背面のエディタは CPU が最大 3 倍遅く出ます。測るときはエディタを前面に置きます。" });
        }
        if (plots.hasMemoryClock && plots.memoryClockChanges > 0) {
            out.push_back(Diagnosis{ DiagnosisLevel::Warning,
                std::format("GPU のメモリのクロックが {} 回切り替わった（{:.0f}〜{:.0f} MHz）", plots.memoryClockChanges, plots.memoryClockMin,
                    plots.memoryClockMax),
                "数える範囲の中で GPU のメモリのクロックが変わりました。GPU の時間はクロックで変わります。タイムラインのグラフの行「GPU: メモリのクロック（MHz）」で、いつ変わったかを見られます。比べるときは、クロックが同じ所どうしで比べます。" });
        }
        if (summary.spikes > 0) {
            out.push_back(Diagnosis{ DiagnosisLevel::Warning,
                std::format("引っかかり {} 回（最大 {} ms）", Text::FormatCount(summary.spikes), Text::FormatMs(static_cast<double>(summary.spikeMax))),
                std::format("範囲の中央値の {:.0f} 倍（{} ms）と {} ms の両方を超えたフレームの数です。「重いフレーム」のタブで中身を見られます。",
                    kSpikeRatio, Text::FormatMs(summary.median * kSpikeRatio), Text::FormatMs(static_cast<double>(kSpikeMinNs))) });
        }
        if (filter.loadingInRange > 0 && !filter.includeLoading) {
            out.push_back(Diagnosis{ DiagnosisLevel::Note,
                std::format("読み込み中の {} フレームを外して数えています", Text::FormatCount(filter.loadingInRange)),
                "シーンの読み込み中のフレームは、数える範囲の行の「読み込み中も数える」を入れると数えます。" });
        }
        if (info.debugBuild) {
            out.push_back(Diagnosis{ DiagnosisLevel::Warning, "Debug 版の記録",
                "Debug 版のエディタの記録です。数字は Development 版より大きく出ます。重さを比べるときは Development 版で測ります。" });
        }
        return out;
    }

    FrameFilter BuildFilter(const FrameSnapshot& frames, const EventTrack& events, size_t first, size_t last, bool includeLoading,
        uint64_t version)
    {
        const size_t complete = CompleteFrameCount(frames);
        FrameFilter filter;
        filter.includeLoading = includeLoading;
        filter.loading = &events.Loading();
        filter.last = std::min(last, complete);
        filter.first = std::min(first, filter.last);
        for (size_t i = filter.first; i < filter.last; ++i) {
            if (filter.IsLoading(i)) {
                ++filter.loadingInRange;
            }
        }
        filter.counted = filter.last - filter.first - (filter.includeLoading ? 0 : filter.loadingInRange);
        filter.version = version;
        return filter;
    }

    FrameFilter MakeFilter(const tracy::Worker& worker, const FrameSnapshot& frames, const EventTrack& events, const RangeSpec& spec)
    {
        const size_t complete = CompleteFrameCount(frames);
        size_t first = spec.afterLoading ? std::min(events.FirstAfterLoading(), complete) : 0;
        size_t last = complete;
        const int64_t origin = worker.GetFirstTime();
        if (spec.fromSeconds >= 0.0) {
            const int64_t from = origin + static_cast<int64_t>(spec.fromSeconds * 1e9);
            while (first < last && frames.At(first).begin < from) {
                ++first;
            }
        }
        if (spec.toSeconds >= 0.0) {
            const int64_t to = origin + static_cast<int64_t>(spec.toSeconds * 1e9);
            size_t end = first;
            while (end < last && frames.At(end).begin < to) {
                ++end;
            }
            last = end;
        }
        return BuildFilter(frames, events, first, last, spec.includeLoading, 0);
    }

    void CopyWholeRecord(const tracy::Worker& worker, FrameSnapshot& frames, EventTrack& events, SourceInfoCache& sources)
    {
        frames.UpdateFrames(worker, false);
        do {
            events.Update(worker, frames, sources);
        } while (!events.Settled(frames));
    }

    std::string FilterRangeText(const FrameSnapshot& frames, const FrameFilter& filter, int64_t origin)
    {
        if (filter.last <= filter.first) {
            return "数える終わったフレームがまだありません";
        }
        std::string text = std::format("フレーム {}〜{} の {} フレーム", Text::FormatCount(frames.Number(filter.first)),
            Text::FormatCount(frames.Number(filter.last - 1)), Text::FormatCount(filter.counted));
        if (filter.loadingInRange > 0 && !filter.includeLoading) {
            text += std::format("（読み込み中の {} フレームは外す）", Text::FormatCount(filter.loadingInRange));
        }
        if (origin != kNoOrigin) {
            text += std::format("・記録の {:.1f}〜{:.1f} 秒", static_cast<double>(frames.At(filter.first).begin - origin) / 1e9,
                static_cast<double>(frames.At(filter.last - 1).end - origin) / 1e9);
        }
        return text;
    }
}
