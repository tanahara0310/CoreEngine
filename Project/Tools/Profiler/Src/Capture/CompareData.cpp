#include "Capture/CompareData.h"

#include "Capture/EventTrack.h"
#include "Capture/SourceInfoCache.h"
#include "TracyWorker.hpp"

#include <algorithm>
#include <map>
#include <utility>

namespace CoreEngine::Profiler
{
    void BuildCompareSide(const tracy::Worker& worker, FrameSnapshot& frames, SourceInfoCache& sources, const EventTrack& events,
        const FrameFilter& filter, CompareSide& side)
    {
        side.info = ReadRecordInfo(worker, events, frames);
        side.rangeText = FilterRangeText(frames, filter, worker.GetFirstTime());
        RangeAnalysis analysis;
        AnalyzeRange(worker, frames, sources, events, filter, 0, analysis);
        side.summary = analysis.summary;
        ZoneStatsOptions options;
        options.groupByName = true;
        CountZoneStats(worker, frames, filter, options, side.cpu, side.gpu);
        side.valid = true;
    }

    std::vector<CompareRow> CompareZones(const CompareSide& before, const CompareSide& after)
    {
        std::vector<CompareRow> rows;
        const auto merge = [&rows](const std::vector<ZoneStatRow>& beforeRows, const std::vector<ZoneStatRow>& afterRows, bool gpu) {
            std::map<std::string, size_t> index;
            const auto rowFor = [&](const ZoneStatRow& stat) -> CompareRow& {
                const auto [it, inserted] = index.try_emplace(stat.name, rows.size());
                if (inserted) {
                    CompareRow row;
                    row.name = stat.name;
                    row.gpu = gpu;
                    row.kind = stat.kind;
                    rows.push_back(std::move(row));
                }
                return rows[it->second];
            };
            for (const ZoneStatRow& stat : beforeRows) {
                CompareRow& row = rowFor(stat);
                row.hasBefore = true;
                row.beforeMedian = stat.median;
                row.beforeMean = stat.perFrame;
            }
            for (const ZoneStatRow& stat : afterRows) {
                CompareRow& row = rowFor(stat);
                row.hasAfter = true;
                row.afterMedian = stat.median;
                row.afterMean = stat.perFrame;
            }
        };
        merge(before.cpu, after.cpu, false);
        merge(before.gpu, after.gpu, true);
        std::stable_sort(rows.begin(), rows.end(), [](const CompareRow& a, const CompareRow& b) {
            const double da = std::abs(a.DiffMean());
            const double db = std::abs(b.DiffMean());
            if (da != db) {
                return da > db;
            }
            return a.name < b.name;
        });
        return rows;
    }
}
