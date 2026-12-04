#include "Capture/ZoneStats.h"

#include "Capture/TracyAccess.h"
#include "Text/TextFormat.h"
#include "TracyWorker.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace CoreEngine::Profiler
{
    namespace
    {
        /// @brief 区間の場所ごとの並びを、1 行に数える組に分ける（名前でまとめるなら同じ名前の場所を 1 組にする）
        template<class Map>
        auto MakeGroups(const tracy::Worker& worker, const Map& map, bool byName)
        {
            using Zones = std::remove_cvref_t<decltype(map.begin()->second)>;
            std::vector<std::vector<std::pair<int16_t, const Zones*>>> groups;
            std::unordered_map<std::string_view, size_t> indexByName;
            for (const auto& [srcloc, zones] : map) {
                if (!byName) {
                    groups.push_back({ { srcloc, &zones } });
                    continue;
                }
                const auto [it, inserted] = indexByName.try_emplace(Access::SourceName(worker, srcloc), groups.size());
                if (inserted) {
                    groups.emplace_back();
                }
                groups[it->second].emplace_back(srcloc, &zones);
            }
            return groups;
        }
    }

    void CountZoneStats(const tracy::Worker& worker, const FrameSnapshot& frames, const FrameFilter& filter, const ZoneStatsOptions& options,
        std::vector<ZoneStatRow>& cpuRows, std::vector<ZoneStatRow>& gpuRows)
    {
        const size_t length = filter.last > filter.first ? filter.last - filter.first : 0;
        const double frameDivisor = filter.counted > 0 ? static_cast<double>(filter.counted) : 1.0;
        std::vector<int64_t> frameSums(length, 0);
        std::vector<uint8_t> frameTouched(length, 0);
        std::vector<uint32_t> touched;
        std::vector<int64_t> values;

        // 1 行について、数えるフレームに始まった回だけを足す
        struct Sum
        {
            uint64_t count = 0;
            int64_t total = 0;
            int64_t max = 0;
            double sumSq = 0.0;
        };
        const auto add = [&](Sum& sum, int64_t start, int64_t time) {
            const size_t frame = FrameContaining(frames, start);
            if (frame == kNoFrame || !filter.Counts(frame)) {
                return;
            }
            ++sum.count;
            sum.total += time;
            sum.max = std::max(sum.max, time);
            sum.sumSq += static_cast<double>(time) * static_cast<double>(time);
            const size_t slot = frame - filter.first;
            frameSums[slot] += time;
            if (frameTouched[slot] == 0) {
                frameTouched[slot] = 1;
                touched.push_back(static_cast<uint32_t>(slot));
            }
        };
        const auto clearFrames = [&]() {
            for (const uint32_t slot : touched) {
                frameSums[slot] = 0;
                frameTouched[slot] = 0;
            }
            touched.clear();
        };
        const auto makeRow = [&](int16_t srcloc, const Sum& sum) {
            const tracy::SourceLocation& location = worker.GetSourceLocation(srcloc);
            ZoneStatRow row;
            row.srcloc = srcloc;
            row.name = worker.GetString(location.name.active ? location.name : location.function);
            row.file = worker.GetString(location.file);
            row.line = location.line;
            row.location = std::format("{}:{}", Text::FileName(row.file), row.line);
            row.kind = ClassifyZone(row.name, row.file);
            row.count = sum.count;
            row.total = sum.total;
            row.max = sum.max;
            const double n = static_cast<double>(sum.count);
            row.mean = static_cast<double>(sum.total) / n;
            row.perFrame = static_cast<double>(sum.total) / frameDivisor;
            if (sum.count > 1) {
                const double squares = sum.sumSq - 2.0 * static_cast<double>(sum.total) * row.mean + row.mean * row.mean * n;
                row.stddev = std::sqrt(std::max(0.0, squares / (n - 1.0)));
            }
            values.clear();
            for (const uint32_t slot : touched) {
                values.push_back(frameSums[slot]);
            }
            clearFrames();
            std::sort(values.begin(), values.end());
            const size_t zeros = filter.counted > values.size() ? filter.counted - values.size() : 0;
            row.median = Percentile(values, zeros, 0.5);
            row.p99 = Percentile(values, zeros, 0.99);
            row.frames = values.size();
            row.frameShare = static_cast<double>(values.size()) / frameDivisor;
            return row;
        };
        const auto countAll = [&](const auto& map, const auto& addZones, std::vector<ZoneStatRow>& rows, bool gpu) {
            rows.clear();
            for (const auto& group : MakeGroups(worker, map, options.groupByName)) {
                Sum sum;
                for (const auto& [srcloc, zones] : group) {
                    addZones(*zones, sum);
                }
                if (sum.count == 0) {
                    clearFrames();
                    continue;
                }
                ZoneStatRow row = makeRow(group.front().first, sum);
                if (gpu) {
                    row.kind = ZoneKind::Render;
                }
                rows.push_back(std::move(row));
            }
        };

        if (options.cpu) {
            countAll(worker.GetSourceLocationZones(), [&](const auto& zones, Sum& sum) {
                for (const auto& entry : zones.zones) {
                    const tracy::ZoneEvent* event = entry.Zone();
                    if (event->IsEndValid()) {
                        add(sum, event->Start(), event->End() - event->Start());
                    }
                }
            }, cpuRows, false);
        }
        if (options.gpu) {
            countAll(worker.GetGpuSourceLocationZones(), [&](const auto& zones, Sum& sum) {
                for (const auto& entry : zones.zones) {
                    const tracy::GpuEvent* event = entry.Zone();
                    if (event->GpuStart() >= 0 && event->GpuEnd() >= 0) {
                        add(sum, event->GpuStart(), event->GpuEnd() - event->GpuStart());
                    }
                }
            }, gpuRows, true);
        }
    }

    void SortByPerFrame(std::vector<ZoneStatRow>& rows)
    {
        std::stable_sort(rows.begin(), rows.end(), [](const ZoneStatRow& a, const ZoneStatRow& b) {
            if (a.perFrame != b.perFrame) {
                return a.perFrame > b.perFrame;
            }
            return a.name < b.name;
        });
    }
}
