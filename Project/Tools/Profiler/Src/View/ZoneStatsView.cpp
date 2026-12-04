#include "View/ZoneStatsView.h"

#include "Editor/ImGui/EditorTheme.h"
#include "Capture/EventTrack.h"
#include "Capture/FrameSnapshot.h"
#include "Capture/TracyAccess.h"
#include "Text/TextFormat.h"
#include "Text/ZoneDescriptions.h"
#include "TracyWorker.hpp"
#include "View/DrawHelpers.h"

#include <imgui.h>
#include <implot.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <format>
#include <limits>

namespace CoreEngine::Profiler
{
    namespace
    {
        namespace Theme = CoreEngine::Editor::Theme;

        /// @brief 受け取りの最中に数え直す間隔（秒）
        constexpr double kLiveCopyInterval = 0.5;

        /// @brief 表の列
        enum Column : int
        {
            kColumnName,
            kColumnKind,
            kColumnCount,
            kColumnTotal,
            kColumnMean,
            kColumnPerFrame,
            kColumnMedian,
            kColumnP99,
            kColumnShare,
            kColumnMax,
            kColumnStddev,
            kColumnLocation,
            kColumnNum,
        };

        /// @brief 種類の色の小さな四角を、今の行の文字の高さの真ん中に描いて、その分だけ右へ進める
        void KindSwatch(ZoneKind kind)
        {
            const float size = ImGui::GetTextLineHeight() * 0.55f;
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            const float top = pos.y + (ImGui::GetTextLineHeight() - size) * 0.5f;
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(pos.x, top), ImVec2(pos.x + size, top + size),
                ImGui::GetColorU32(ZoneKindColor(kind)), 1.5f);
            ImGui::Dummy(ImVec2(size, ImGui::GetTextLineHeight()));
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        }

        /// @brief セルの右端に寄せて文字を出す
        void TextRight(const std::string& text)
        {
            const float width = ImGui::CalcTextSize(text.c_str()).x;
            const float space = ImGui::GetContentRegionAvail().x - width;
            if (space > 0.0f) {
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + space);
            }
            ImGui::TextUnformatted(text.c_str());
        }

        /// @brief 分布の横の 10 の累乗 1 つあたりの棒の数
        constexpr int kBinsPerDecade = 10;

        std::string Ms(double nanoseconds)
        {
            return Text::FormatMs(nanoseconds) + " ms";
        }

        /// @brief 割合の文字（0.5 → "50 %"、0.004 → "< 1 %"）
        std::string Share(double share)
        {
            if (share > 0.0 && share < 0.01) {
                return "< 1 %";
            }
            return std::format("{:.0f} %", share * 100.0);
        }

        /// @brief 分布の目盛りの字（decade はナノ秒の 10 の累乗の指数）
        std::string DecadeLabel(int decade)
        {
            if (decade >= 6) {
                uint64_t ms = 1;
                for (int i = 6; i < decade; ++i) {
                    ms *= 10;
                }
                return Text::FormatCount(ms) + " ms";
            }
            return std::format("{:.{}f} ms", std::pow(10.0, decade - 6), 6 - decade);
        }

        /// @brief 目標と比べた色（目標の中は描画の青）
        ImVec4 LevelColor(int64_t duration, int64_t target)
        {
            switch (FrameLevelOf(duration, target)) {
            case FrameLevel::Far: return Theme::kError;
            case FrameLevel::Over: return Theme::kWarm;
            default: return Theme::kAccentHover;
            }
        }

        /// @brief 時間の並びから分布を作る（values は並べ替える）
        template<class Histogram>
        void BuildHistogram(Histogram& histogram, std::vector<int64_t>& values, int64_t target)
        {
            histogram = Histogram{};
            histogram.count = values.size();
            if (values.empty()) {
                return;
            }
            std::sort(values.begin(), values.end());
            histogram.min = values.front();
            histogram.max = values.back();
            histogram.median = Percentile(values, 0, 0.5);
            for (const int64_t time : values) {
                if (FrameLevelOf(time, target) != FrameLevel::Normal) {
                    ++histogram.overTarget;
                }
            }
            const double low = std::log10(static_cast<double>(std::max<int64_t>(histogram.min, 1)));
            const double high = std::log10(static_cast<double>(std::max<int64_t>(histogram.max, 1)));
            histogram.firstDecade = static_cast<int>(std::floor(low));
            const int lastDecade = std::max(static_cast<int>(std::ceil(high)), histogram.firstDecade + 2);
            histogram.decades = lastDecade - histogram.firstDecade;
            histogram.bins.assign(static_cast<size_t>(histogram.decades * kBinsPerDecade), 0);
            for (const int64_t time : values) {
                const double position = (std::log10(static_cast<double>(std::max<int64_t>(time, 1))) - histogram.firstDecade) * kBinsPerDecade;
                const int bin = std::clamp(static_cast<int>(std::floor(position)), 0, static_cast<int>(histogram.bins.size()) - 1);
                ++histogram.bins[static_cast<size_t>(bin)];
            }
        }

        /// @brief 数える範囲の言葉
        std::string RangeText(const FrameSnapshot& frames, const FrameFilter& filter)
        {
            if (filter.last <= filter.first) {
                return "数える終わったフレームがまだありません";
            }
            std::string text = std::format("フレーム {}〜{} の {} フレーム", Text::FormatCount(frames.Number(filter.first)),
                Text::FormatCount(frames.Number(filter.last - 1)), Text::FormatCount(filter.counted));
            if (filter.loadingInRange > 0 && !filter.includeLoading) {
                text += std::format("（読み込み中の {} フレームは外す）", Text::FormatCount(filter.loadingInRange));
            }
            return text;
        }
    }

    void ZoneStatsView::Reset()
    {
        cpuRows_.clear();
        gpuRows_.clear();
        visible_.clear();
        cpuCounted_ = false;
        gpuCounted_ = false;
        waitingForStatistics_ = false;
        lastCountTime_ = -1.0;
        counted_ = CountedRange{};
        countedFrames_ = 0;
        rangeText_.clear();
        needsSort_ = true;
        needsVisible_ = true;
        hasSelection_ = false;
        distribution_ = Distribution{};
        distributionRange_ = CountedRange{};
        lastDistribution_ = -1.0;
    }

    void ZoneStatsView::Update(const tracy::Worker& worker, const FrameSnapshot& frames, const FrameFilter& filter, bool live, double now)
    {
        const bool cpuReady = worker.AreSourceLocationZonesReady();
        const bool gpuReady = worker.AreGpuSourceLocationZonesReady();
        waitingForStatistics_ = !cpuReady;

        const bool changed = !counted_.valid || counted_.version != filter.version || counted_.first != filter.first;
        const bool grown = counted_.last != filter.last;
        const bool becameReady = (cpuReady && !cpuCounted_) || (gpuReady && !gpuCounted_);
        bool count = changed || becameReady;
        if (!count && grown) {
            count = !live || lastCountTime_ < 0.0 || now - lastCountTime_ >= kLiveCopyInterval;
        }
        if (!count || (!cpuReady && !gpuReady)) {
            return;
        }
        CountRows(worker, frames, filter, cpuReady, gpuReady);
        counted_ = CountedRange{ true, filter.version, filter.first, filter.last };
        countedFrames_ = filter.counted;
        rangeText_ = RangeText(frames, filter);
        lastCountTime_ = now;
    }

    void ZoneStatsView::CountRows(const tracy::Worker& worker, const FrameSnapshot& frames, const FrameFilter& filter, bool countCpu, bool countGpu)
    {
        const size_t length = filter.last > filter.first ? filter.last - filter.first : 0;
        const double frameDivisor = filter.counted > 0 ? static_cast<double>(filter.counted) : 1.0;
        std::vector<int64_t> frameSums(length, 0);
        std::vector<uint8_t> frameTouched(length, 0);
        std::vector<uint32_t> touched;
        std::vector<int64_t> values;

        // 1 つの区間の場所について、数えるフレームに始まった回だけを足す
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
                frameSums[slot] = 0;
                frameTouched[slot] = 0;
            }
            touched.clear();
            std::sort(values.begin(), values.end());
            const size_t zeros = filter.counted > values.size() ? filter.counted - values.size() : 0;
            row.median = Percentile(values, zeros, 0.5);
            row.p99 = Percentile(values, zeros, 0.99);
            row.frames = values.size();
            row.frameShare = static_cast<double>(values.size()) / frameDivisor;
            return row;
        };

        if (countCpu) {
            cpuRows_.clear();
            for (const auto& [srcloc, zones] : worker.GetSourceLocationZones()) {
                Sum sum;
                for (const auto& entry : zones.zones) {
                    const tracy::ZoneEvent* event = entry.Zone();
                    if (!event->IsEndValid()) {
                        continue;
                    }
                    add(sum, event->Start(), event->End() - event->Start());
                }
                if (sum.count == 0) {
                    for (const uint32_t slot : touched) {
                        frameSums[slot] = 0;
                        frameTouched[slot] = 0;
                    }
                    touched.clear();
                    continue;
                }
                cpuRows_.push_back(makeRow(srcloc, sum));
            }
            cpuCounted_ = true;
        }
        if (countGpu) {
            gpuRows_.clear();
            for (const auto& [srcloc, zones] : worker.GetGpuSourceLocationZones()) {
                Sum sum;
                for (const auto& entry : zones.zones) {
                    const tracy::GpuEvent* event = entry.Zone();
                    if (event->GpuStart() < 0 || event->GpuEnd() < 0) {
                        continue;
                    }
                    add(sum, event->GpuStart(), event->GpuEnd() - event->GpuStart());
                }
                if (sum.count == 0) {
                    for (const uint32_t slot : touched) {
                        frameSums[slot] = 0;
                        frameTouched[slot] = 0;
                    }
                    touched.clear();
                    continue;
                }
                ZoneStatRow row = makeRow(srcloc, sum);
                row.kind = ZoneKind::Render;
                gpuRows_.push_back(std::move(row));
            }
            gpuCounted_ = true;
        }
        needsSort_ = true;
    }

    void ZoneStatsView::SortRows(std::vector<ZoneStatRow>& rows) const
    {
        const auto key = [this](const ZoneStatRow& a, const ZoneStatRow& b) -> int {
            const auto compare = [](auto x, auto y) { return (x < y) ? -1 : (y < x ? 1 : 0); };
            switch (sortColumn_) {
            case kColumnName: return a.name.compare(b.name);
            case kColumnKind: return compare(static_cast<int>(a.kind), static_cast<int>(b.kind));
            case kColumnCount: return compare(a.count, b.count);
            case kColumnTotal: return compare(a.total, b.total);
            case kColumnMean: return compare(a.mean, b.mean);
            case kColumnPerFrame: return compare(a.perFrame, b.perFrame);
            case kColumnMedian: return compare(a.median, b.median);
            case kColumnP99: return compare(a.p99, b.p99);
            case kColumnShare: return compare(a.frameShare, b.frameShare);
            case kColumnMax: return compare(a.max, b.max);
            case kColumnStddev: return compare(a.stddev, b.stddev);
            case kColumnLocation: return a.location.compare(b.location);
            default: return 0;
            }
        };
        std::stable_sort(rows.begin(), rows.end(), [&](const ZoneStatRow& a, const ZoneStatRow& b) {
            int order = key(a, b);
            if (order == 0) {
                order = (a.total < b.total) ? 1 : (b.total < a.total ? -1 : a.name.compare(b.name));
                return order < 0;
            }
            return sortAscending_ ? order < 0 : order > 0;
        });
    }

    void ZoneStatsView::RebuildVisible()
    {
        visible_.clear();
        const std::vector<ZoneStatRow>& rows = showGpu_ ? gpuRows_ : cpuRows_;
        for (const ZoneStatRow& row : rows) {
            if (!showGpu_ && kindFilter_ >= 0 && static_cast<int>(row.kind) != kindFilter_) {
                continue;
            }
            if (nameFilter_[0] != '\0'
                && !Text::ContainsIgnoreCase(row.name, nameFilter_)
                && !Text::ContainsIgnoreCase(row.location, nameFilter_)) {
                continue;
            }
            visible_.push_back(&row);
        }
    }

    void ZoneStatsView::UpdateSelection(const tracy::Worker& worker, const FrameSnapshot& frames, const FrameFilter& filter,
        const ViewState& view, bool live, double now)
    {
        if (!hasSelection_) {
            distribution_.valid = false;
            return;
        }
        const bool changed = !distribution_.valid || distribution_.srcloc != selectionSrcloc_ || distribution_.gpu != selectionGpu_
            || distribution_.target != view.TargetNs() || !distributionRange_.valid || distributionRange_.version != filter.version
            || distributionRange_.first != filter.first;
        const bool grown = distributionRange_.last != filter.last;
        bool refresh = changed;
        if (!refresh && grown) {
            refresh = !live || now - lastDistribution_ >= kLiveCopyInterval;
        }
        if (!refresh) {
            return;
        }
        const bool ready = selectionGpu_ ? worker.AreGpuSourceLocationZonesReady() : worker.AreSourceLocationZonesReady();
        if (!ready) {
            distribution_.valid = false;
            return;
        }
        lastDistribution_ = now;
        distributionRange_ = CountedRange{ true, filter.version, filter.first, filter.last };

        Distribution distribution;
        distribution.valid = true;
        distribution.gpu = selectionGpu_;
        distribution.srcloc = selectionSrcloc_;
        distribution.target = view.TargetNs();
        distribution.countedFrames = filter.counted;
        const tracy::SourceLocation& location = worker.GetSourceLocation(selectionSrcloc_);
        distribution.name = worker.GetString(location.name.active ? location.name : location.function);
        const std::string file = worker.GetString(location.file);
        distribution.description = ZoneDescriptions::Instance().Describe(distribution.name, file);
        distribution.location = std::format("{}:{}", Text::FileName(file), location.line);

        const size_t length = filter.last > filter.first ? filter.last - filter.first : 0;
        std::vector<int64_t> frameSums(length, 0);
        std::vector<int64_t> callTimes;
        int64_t longestStart = 0;
        int64_t longest = -1;
        const tracy::GpuEvent* longestGpu = nullptr;
        const auto add = [&](int64_t start, int64_t time) -> bool {
            const size_t frame = FrameContaining(frames, start);
            if (frame == kNoFrame || !filter.Counts(frame)) {
                return false;
            }
            callTimes.push_back(time);
            frameSums[frame - filter.first] += time;
            return true;
        };
        if (!selectionGpu_) {
            const auto& map = worker.GetSourceLocationZones();
            if (const auto it = map.find(selectionSrcloc_); it != map.end()) {
                for (const auto& entry : it->second.zones) {
                    const tracy::ZoneEvent* event = entry.Zone();
                    if (!event->IsEndValid()) {
                        continue;
                    }
                    const int64_t time = event->End() - event->Start();
                    if (add(event->Start(), time) && time > longest) {
                        longest = time;
                        longestStart = event->Start();
                        distribution.maxRef = ZoneRef{ event, nullptr, worker.DecompressThread(entry.Thread()) };
                    }
                }
            }
        } else {
            const auto& map = worker.GetGpuSourceLocationZones();
            if (const auto it = map.find(selectionSrcloc_); it != map.end()) {
                for (const auto& entry : it->second.zones) {
                    const tracy::GpuEvent* event = entry.Zone();
                    if (event->GpuStart() < 0 || event->GpuEnd() < 0) {
                        continue;
                    }
                    const int64_t time = event->GpuEnd() - event->GpuStart();
                    if (add(event->GpuStart(), time) && time > longest) {
                        longest = time;
                        longestStart = event->GpuStart();
                        longestGpu = event;
                    }
                }
            }
        }

        // 推移と、1 フレームごとの合計
        size_t heaviestFrame = kNoFrame;
        std::vector<int64_t> frameValues;
        distribution.trendFirst = filter.first;
        distribution.trendX.resize(length);
        distribution.trendY.resize(length);
        for (size_t k = 0; k < length; ++k) {
            const size_t frame = filter.first + k;
            distribution.trendX[k] = static_cast<double>(frames.Number(frame));
            if (!filter.Counts(frame)) {
                distribution.trendY[k] = std::numeric_limits<double>::quiet_NaN();
                continue;
            }
            distribution.trendY[k] = static_cast<double>(frameSums[k]) / 1'000'000.0;
            if (frameSums[k] > 0) {
                frameValues.push_back(frameSums[k]);
                if (heaviestFrame == kNoFrame || frameSums[k] > frameSums[heaviestFrame - filter.first]) {
                    heaviestFrame = frame;
                }
            }
        }
        int64_t frameTotal = 0;
        for (const int64_t value : frameValues) {
            frameTotal += value;
        }
        distribution.perFrameMean = filter.counted > 0 ? static_cast<double>(frameTotal) / static_cast<double>(filter.counted) : 0.0;
        {
            std::vector<int64_t> sorted = frameValues;
            std::sort(sorted.begin(), sorted.end());
            const size_t zeros = filter.counted > sorted.size() ? filter.counted - sorted.size() : 0;
            distribution.perFrameP99 = Percentile(sorted, zeros, 0.99);
        }
        BuildHistogram(distribution.calls, callTimes, distribution.target);
        BuildHistogram(distribution.frames, frameValues, distribution.target);

        if (longest >= 0) {
            distribution.maxFrame = frames.FindFrame(longestStart);
        }

        // GPU のいちばん長い 1 回が載っている GPU のキューを探す
        const auto& contexts = worker.GetGpuData();
        const auto findQueue = [&](const tracy::GpuEvent* event, int64_t start) {
            for (size_t context = 0; context < contexts.size(); ++context) {
                for (const auto& entry : contexts[context]->threadData) {
                    if (Access::FindGpu(worker, entry.second.timeline, selectionSrcloc_, start, start + 1) == event) {
                        return ZoneRef{ nullptr, event, context };
                    }
                }
            }
            return ZoneRef{};
        };
        if (longestGpu) {
            distribution.maxRef = findQueue(longestGpu, longestStart);
        }

        // 合計がいちばん長かったフレームの、いちばん長い 1 回
        if (heaviestFrame != kNoFrame) {
            distribution.heaviestFrame = heaviestFrame;
            const FrameTime& frame = frames.At(heaviestFrame);
            int64_t best = -1;
            if (!selectionGpu_) {
                const auto& map = worker.GetSourceLocationZones();
                if (const auto it = map.find(selectionSrcloc_); it != map.end()) {
                    for (const auto& entry : it->second.zones) {
                        const tracy::ZoneEvent* event = entry.Zone();
                        if (!event->IsEndValid() || event->Start() < frame.begin || event->Start() >= frame.end) {
                            continue;
                        }
                        if (event->End() - event->Start() > best) {
                            best = event->End() - event->Start();
                            distribution.heaviestRef = ZoneRef{ event, nullptr, worker.DecompressThread(entry.Thread()) };
                        }
                    }
                }
            } else {
                const auto& map = worker.GetGpuSourceLocationZones();
                const tracy::GpuEvent* bestEvent = nullptr;
                if (const auto it = map.find(selectionSrcloc_); it != map.end()) {
                    for (const auto& entry : it->second.zones) {
                        const tracy::GpuEvent* event = entry.Zone();
                        if (event->GpuStart() < frame.begin || event->GpuStart() >= frame.end || event->GpuEnd() < 0) {
                            continue;
                        }
                        if (event->GpuEnd() - event->GpuStart() > best) {
                            best = event->GpuEnd() - event->GpuStart();
                            bestEvent = event;
                        }
                    }
                }
                if (bestEvent) {
                    distribution.heaviestRef = findQueue(bestEvent, bestEvent->GpuStart());
                }
            }
        }
        distribution_ = std::move(distribution);
    }

    void ZoneStatsView::Draw(const FrameSnapshot& frames, const EventTrack& events, ViewState& view)
    {
        if (needsSort_) {
            SortRows(cpuRows_);
            SortRows(gpuRows_);
            needsSort_ = false;
            needsVisible_ = true;
        }
        if (needsVisible_) {
            RebuildVisible();
            needsVisible_ = false;
        }

        DrawToolbar();
        ImGui::Spacing();
        const bool showDistribution = hasSelection_ && selectionGpu_ == showGpu_;
        const float panelHeight = std::max(ImGui::GetTextLineHeight() * 14.0f, infoHeight_ + ImGui::GetStyle().WindowPadding.y * 2.0f + 2.0f);
        DrawTable(showDistribution ? panelHeight : 0.0f);
        if (showDistribution) {
            DrawDistribution(frames, events, view);
        }
    }

    void ZoneStatsView::ShowName(const std::string& name, bool gpu)
    {
        std::snprintf(nameFilter_, sizeof(nameFilter_), "%s", name.c_str());
        kindFilter_ = -1;
        showGpu_ = gpu;
        needsVisible_ = true;
    }

    void ZoneStatsView::DrawToolbar()
    {
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.35f);
        ImGui::TextUnformatted("区間の統計");
        ImGui::PopFont();

        const std::vector<ZoneStatRow>& rows = showGpu_ ? gpuRows_ : cpuRows_;
        ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextDim);
        if (waitingForStatistics_ || !counted_.valid) {
            ImGui::TextUnformatted("区間を集計しています…");
        } else {
            ImGui::Text("%s を数えています・区間は %s 種類。平均は 1 回あたり、1 フレーム・中央値・p99 は 1 フレームあたりの時間です。",
                rangeText_.c_str(), Text::FormatCount(rows.size()).c_str());
        }
        ImGui::PopStyleColor();
        ImGui::Spacing();

        if (Draw::ToggleButton("CPU", !showGpu_)) {
            showGpu_ = false;
            needsVisible_ = true;
        }
        ImGui::SameLine(0.0f, 2.0f);
        if (Draw::ToggleButton("GPU", showGpu_)) {
            showGpu_ = true;
            needsVisible_ = true;
        }

        if (!showGpu_) {
            ImGui::SameLine(0.0f, 18.0f);
            if (Draw::ToggleButton("すべて", kindFilter_ < 0)) {
                kindFilter_ = -1;
                needsVisible_ = true;
            }
            for (int i = 0; i < static_cast<int>(ZoneKind::Count); ++i) {
                const ZoneKind kind = static_cast<ZoneKind>(i);
                const ImVec4 color = ZoneKindColor(kind);
                ImGui::SameLine(0.0f, 4.0f);
                if (Draw::ToggleButton(ZoneKindLabel(kind), kindFilter_ == i, &color)) {
                    kindFilter_ = (kindFilter_ == i) ? -1 : i;
                    needsVisible_ = true;
                }
            }
        }

        ImGui::SameLine(0.0f, 18.0f);
        ImGui::SetNextItemWidth(std::max(160.0f, ImGui::GetContentRegionAvail().x));
        if (ImGui::InputTextWithHint("##nameFilter", "名前か場所で絞り込む", nameFilter_, sizeof(nameFilter_))) {
            needsVisible_ = true;
        }
    }

    void ZoneStatsView::DrawTable(float panelHeight)
    {
        const std::vector<ZoneStatRow>& rows = showGpu_ ? gpuRows_ : cpuRows_;
        if (rows.empty()) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextDim);
            ImGui::TextUnformatted(showGpu_ ? "数える範囲に GPU の区間はありません。" : "数える範囲に区間はありません。");
            ImGui::PopStyleColor();
            return;
        }

        const ImGuiTableFlags flags = ImGuiTableFlags_Sortable | ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable
            | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_BordersOuterH
            | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
        const float footerHeight = ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
        if (!ImGui::BeginTable("##zoneStatsRange", kColumnNum, flags, ImVec2(0.0f, -(footerHeight + panelHeight)))) {
            return;
        }

        const float numberWidth = ImGui::CalcTextSize("000,000.0").x;
        const float sortArrowWidth = ImGui::GetFontSize() + ImGui::GetStyle().ItemInnerSpacing.x;
        const auto numberColumnWidth = [&](const char* label) {
            return std::max(numberWidth, ImGui::CalcTextSize(label).x + sortArrowWidth);
        };
        constexpr ImGuiTableColumnFlags kNumberFlags = ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_PreferSortDescending;
        ImGui::TableSetupScrollFreeze(1, 1);
        ImGui::TableSetupColumn("区間", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_NoHide, 0.0f, kColumnName);
        ImGui::TableSetupColumn("種類", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("■ フレームの枠").x, kColumnKind);
        ImGui::TableSetupColumn("回数", kNumberFlags, numberColumnWidth("回数"), kColumnCount);
        ImGui::TableSetupColumn("合計 ms", kNumberFlags | ImGuiTableColumnFlags_DefaultSort, numberColumnWidth("合計 ms"), kColumnTotal);
        ImGui::TableSetupColumn("平均 ms", kNumberFlags, numberColumnWidth("平均 ms"), kColumnMean);
        ImGui::TableSetupColumn("1 フレーム ms", kNumberFlags, numberColumnWidth("1 フレーム ms"), kColumnPerFrame);
        ImGui::TableSetupColumn("中央値 ms", kNumberFlags, numberColumnWidth("中央値 ms"), kColumnMedian);
        ImGui::TableSetupColumn("p99 ms", kNumberFlags, numberColumnWidth("p99 ms"), kColumnP99);
        ImGui::TableSetupColumn("出たフレーム", kNumberFlags, numberColumnWidth("出たフレーム"), kColumnShare);
        ImGui::TableSetupColumn("最大 ms", kNumberFlags, numberColumnWidth("最大 ms"), kColumnMax);
        ImGui::TableSetupColumn("ばらつき ms", kNumberFlags | ImGuiTableColumnFlags_DefaultHide, numberColumnWidth("ばらつき ms"), kColumnStddev);
        ImGui::TableSetupColumn("場所", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("GameObjectManager.cpp:182").x, kColumnLocation);
        ImGui::TableHeadersRow();

        if (ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs(); specs && specs->SpecsDirty) {
            if (specs->SpecsCount > 0) {
                sortColumn_ = static_cast<int>(specs->Specs[0].ColumnUserID);
                sortAscending_ = specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending;
            }
            specs->SpecsDirty = false;
            SortRows(cpuRows_);
            SortRows(gpuRows_);
            RebuildVisible();
        }

        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(visible_.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const ZoneStatRow& row = *visible_[static_cast<size_t>(i)];
                ImGui::TableNextRow();
                ImGui::PushID(i);

                ImGui::TableSetColumnIndex(kColumnName);
                const bool selected = hasSelection_ && selectionGpu_ == showGpu_ && selectionSrcloc_ == row.srcloc;
                if (ImGui::Selectable("##row", selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
                    hasSelection_ = true;
                    selectionGpu_ = showGpu_;
                    selectionSrcloc_ = row.srcloc;
                }
                if (ImGui::BeginItemTooltip()) {
                    ImGui::PushTextWrapPos(ImGui::GetTextLineHeight() * 32.0f);
                    ImGui::TextUnformatted(row.name.c_str());
                    const std::string description = ZoneDescriptions::Instance().Describe(row.name, row.file);
                    if (!description.empty()) {
                        ImGui::TextUnformatted(description.c_str());
                    }
                    ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextDim);
                    ImGui::Text("%s・%s:%u", ZoneKindLabel(row.kind), row.file.c_str(), row.line);
                    ImGui::PopStyleColor();
                    ImGui::Text("1 回あたり %s ms・1 フレームあたり %s ms（中央値 %s ms・p99 %s ms）・最大 %s ms",
                        Text::FormatMs(row.mean).c_str(), Text::FormatMs(row.perFrame).c_str(), Text::FormatMs(row.median).c_str(),
                        Text::FormatMs(row.p99).c_str(), Text::FormatMs(static_cast<double>(row.max)).c_str());
                    ImGui::Text("数える %s フレームのうち %s フレームに出てきました。", Text::FormatCount(countedFrames_).c_str(),
                        Text::FormatCount(row.frames).c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
                if (ImGui::BeginPopupContextItem("##rowMenu")) {
                    if (ImGui::MenuItem("名前をコピー")) {
                        ImGui::SetClipboardText(row.name.c_str());
                    }
                    if (ImGui::MenuItem("場所をコピー")) {
                        ImGui::SetClipboardText(std::format("{}:{}", row.file, row.line).c_str());
                    }
                    ImGui::EndPopup();
                }
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::TextUnformatted(row.name.c_str());

                ImGui::TableSetColumnIndex(kColumnKind);
                KindSwatch(row.kind);
                ImGui::TextUnformatted(ZoneKindLabel(row.kind));

                ImGui::TableSetColumnIndex(kColumnCount);
                TextRight(Text::FormatCount(row.count));
                ImGui::TableSetColumnIndex(kColumnTotal);
                TextRight(Text::FormatMs(static_cast<double>(row.total)));
                ImGui::TableSetColumnIndex(kColumnMean);
                TextRight(Text::FormatMs(row.mean));
                ImGui::TableSetColumnIndex(kColumnPerFrame);
                TextRight(Text::FormatMs(row.perFrame));
                ImGui::TableSetColumnIndex(kColumnMedian);
                TextRight(Text::FormatMs(row.median));
                ImGui::TableSetColumnIndex(kColumnP99);
                TextRight(Text::FormatMs(row.p99));
                ImGui::TableSetColumnIndex(kColumnShare);
                TextRight(Share(row.frameShare));
                ImGui::TableSetColumnIndex(kColumnMax);
                TextRight(Text::FormatMs(static_cast<double>(row.max)));
                ImGui::TableSetColumnIndex(kColumnStddev);
                TextRight(Text::FormatMs(row.stddev));

                ImGui::TableSetColumnIndex(kColumnLocation);
                ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextDim);
                ImGui::TextUnformatted(row.location.c_str());
                ImGui::PopStyleColor();

                ImGui::PopID();
            }
        }
        ImGui::EndTable();

        ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextMute);
        if (visible_.empty()) {
            ImGui::TextUnformatted("当てはまる区間がありません。");
        } else {
            ImGui::Text("%s / %s 種類を表示。中央値と p99 は、出なかったフレームを 0 として並べた値です。行をクリックすると推移と分布が出ます。右クリックで名前と場所をコピーできます。",
                Text::FormatCount(visible_.size()).c_str(), Text::FormatCount(rows.size()).c_str());
        }
        ImGui::PopStyleColor();
    }

    void ZoneStatsView::DrawDistribution(const FrameSnapshot& frames, const EventTrack& events, ViewState& view)
    {
        const float lineHeight = ImGui::GetTextLineHeight();
        const Distribution& distribution = distribution_;
        ImGui::PushStyleColor(ImGuiCol_ChildBg, Theme::kWindow);
        ImGui::BeginChild("##statsSelection", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding);
        const float available = ImGui::GetContentRegionAvail().x;
        const float infoWidth = std::clamp(available * 0.22f, lineHeight * 17.0f, lineHeight * 30.0f);
        ImGui::BeginChild("##statsInfo", ImVec2(infoWidth, 0.0f));

        ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextDim);
        ImGui::TextUnformatted("選んだ行");
        ImGui::PopStyleColor();
        const Histogram& shown = perFrameDistribution_ ? distribution.frames : distribution.calls;
        if (!distribution.valid) {
            ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextMute);
            ImGui::TextUnformatted("集計しています…");
            ImGui::PopStyleColor();
        } else {
            ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.35f);
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(distribution.name.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopFont();
            ImGui::PushTextWrapPos(0.0f);
            if (!distribution.description.empty()) {
                ImGui::TextUnformatted(distribution.description.c_str());
            }
            ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextDim);
            ImGui::Text("%s%s", distribution.gpu ? "GPU・" : "", distribution.location.c_str());
            ImGui::PopStyleColor();
            ImGui::Spacing();

            std::string sentence;
            if (distribution.calls.count == 0) {
                sentence = "数える範囲には出てきません。";
            } else if (!perFrameDistribution_) {
                sentence = std::format("範囲の {} 回のうち半分は {} 以下で、いちばん長い 1 回は {}（フレーム {}）です。",
                    Text::FormatCount(distribution.calls.count), Ms(distribution.calls.median),
                    Ms(static_cast<double>(distribution.calls.max)), Text::FormatCount(frames.Number(distribution.maxFrame)));
                if (distribution.calls.overTarget > 0) {
                    sentence += std::format("目標の {:.1f} ms を超えた回が {} 回あります。",
                        static_cast<double>(distribution.target) / 1'000'000.0, Text::FormatCount(distribution.calls.overTarget));
                }
            } else {
                sentence = std::format("数える {} フレームのうち {} フレームに出て、1 フレームあたりの平均は {}、p99 は {}、いちばん重いフレームは {}（フレーム {}）です。",
                    Text::FormatCount(distribution.countedFrames), Text::FormatCount(distribution.frames.count), Ms(distribution.perFrameMean),
                    Ms(distribution.perFrameP99), Ms(static_cast<double>(distribution.frames.max)),
                    Text::FormatCount(frames.Number(distribution.heaviestFrame)));
            }
            ImGui::TextUnformatted(sentence.c_str());
            ImGui::PopTextWrapPos();
        }

        ImGui::Spacing();
        const bool canOpen = distribution.valid && (perFrameDistribution_ ? distribution.heaviestRef.IsValid() : distribution.maxRef.IsValid());
        ImGui::BeginDisabled(!canOpen);
        if (Draw::AccentButton(perFrameDistribution_ ? "いちばん重いフレームを開く" : "最大のフレームを開く")) {
            SelectFrame(view, frames, perFrameDistribution_ ? distribution.heaviestFrame : distribution.maxFrame);
            view.followLatest = false;
            view.selectedZone = perFrameDistribution_ ? distribution.heaviestRef : distribution.maxRef;
            view.tab = ViewTab::Timeline;
            view.tabRequested = true;
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip(perFrameDistribution_ ? "合計がいちばん長かったフレームを選び、タイムラインでその中のいちばん長い 1 回を開きます。"
                                                    : "いちばん長かった 1 回のフレームを選び、タイムラインでその区間を開きます。");
        ImGui::SameLine();
        if (ImGui::Button("選ぶのをやめる")) {
            hasSelection_ = false;
        }
        infoHeight_ = ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y;
        ImGui::EndChild();

        ImGui::SameLine(0.0f, lineHeight * 1.2f);
        const float rest = ImGui::GetContentRegionAvail().x;
        const float trendWidth = std::max(lineHeight * 12.0f, rest * 0.58f);
        ImGui::BeginChild("##statsTrend", ImVec2(trendWidth, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        if (distribution.valid) {
            DrawTrend(frames, events, view);
        }
        ImGui::EndChild();

        ImGui::SameLine(0.0f, lineHeight * 1.2f);
        ImGui::BeginChild("##statsHistogram", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None,
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        if (Draw::ToggleButton("1 回ごと", !perFrameDistribution_)) {
            perFrameDistribution_ = false;
        }
        ImGui::SameLine(0.0f, 2.0f);
        if (Draw::ToggleButton("1 フレームごと", perFrameDistribution_)) {
            perFrameDistribution_ = true;
        }
        ImGui::SetItemTooltip("出てきたフレームごとに、そのフレームの中の合計を 1 つとして並べます（出なかったフレームは入れません）。");
        if (distribution.valid && shown.count > 0) {
            DrawHistogram(shown, perFrameDistribution_ ? "出てきたフレームごとの合計の分布（横は対数）" : "1 回ごとの時間の分布（横は対数）");
        }
        ImGui::EndChild();

        ImGui::EndChild();
        ImGui::PopStyleColor();
    }

    void ZoneStatsView::DrawTrend(const FrameSnapshot& frames, const EventTrack& events, ViewState& view)
    {
        const Distribution& distribution = distribution_;
        const int count = static_cast<int>(distribution.trendY.size());
        ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextDim);
        ImGui::Text("フレームごとの合計の推移（数える範囲の %s フレーム・数えないフレームは線を切る）", Text::FormatCount(distribution.countedFrames).c_str());
        ImGui::PopStyleColor();
        if (count == 0) {
            return;
        }

        ImPlot::PushStyleColor(ImPlotCol_PlotBg, Theme::kField);
        ImPlot::PushStyleColor(ImPlotCol_FrameBg, Theme::WithAlpha(Theme::kField, 0.0f));
        const ImPlotFlags plotFlags = ImPlotFlags_NoLegend | ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect | ImPlotFlags_NoMouseText;
        if (ImPlot::BeginPlot("##zoneTrend", ImVec2(-1.0f, -1.0f), plotFlags)) {
            ImPlot::SetupAxes(nullptr, nullptr, ImPlotAxisFlags_AutoFit | ImPlotAxisFlags_NoMenus, ImPlotAxisFlags_AutoFit | ImPlotAxisFlags_NoMenus);
            ImPlot::SetupAxisFormat(ImAxis_X1, "%.0f");
            ImPlot::SetupAxisFormat(ImAxis_Y1, "%g ms");

            // 出来事の縦の線（群ごとに色を分ける）
            const double firstX = distribution.trendX.front();
            const double lastX = distribution.trendX.back();
            std::vector<double> lines;
            std::vector<std::string> drawnGroups;
            for (const ProfileEvent& event : events.Events()) {
                if (event.frame == kNoFrame || std::find(drawnGroups.begin(), drawnGroups.end(), event.group) != drawnGroups.end()) {
                    continue;
                }
                lines.clear();
                for (const ProfileEvent& other : events.Events()) {
                    if (other.group != event.group || other.frame == kNoFrame) {
                        continue;
                    }
                    const double x = static_cast<double>(frames.Number(other.frame));
                    if (x >= firstX && x <= lastX) {
                        lines.push_back(x);
                    }
                }
                drawnGroups.push_back(event.group);
                if (lines.empty()) {
                    continue;
                }
                ImPlotSpec spec;
                spec.LineColor = Theme::WithAlpha(Draw::EventColor(event.group), 0.8f);
                spec.Flags = ImPlotItemFlags_NoLegend | ImPlotItemFlags_NoFit;
                const std::string id = "##event" + event.group;
                ImPlot::PlotInfLines(id.c_str(), lines.data(), static_cast<int>(lines.size()), spec);
            }

            // 1 フレームあたりの平均
            if (distribution.perFrameMean > 0.0) {
                const double mean = distribution.perFrameMean / 1'000'000.0;
                ImPlotSpec spec;
                spec.LineColor = Theme::kTextMute;
                spec.Flags = static_cast<ImPlotItemFlags>(ImPlotInfLinesFlags_Horizontal) | ImPlotItemFlags_NoLegend | ImPlotItemFlags_NoFit;
                ImPlot::PlotInfLines("##mean", &mean, 1, spec);
            }

            ImPlotSpec line;
            line.LineColor = distribution.gpu ? ZoneKindColor(ZoneKind::Render) : Theme::kAccentHover;
            line.Flags = ImPlotLineFlags_SkipNaN;
            ImPlot::PlotLine("##trend", distribution.trendX.data(), distribution.trendY.data(), count, line);

            if (ImPlot::IsPlotHovered()) {
                const ImPlotPoint mouse = ImPlot::GetPlotMousePos();
                const long long offset = std::llround(mouse.x - firstX);
                const size_t k = static_cast<size_t>(std::clamp<long long>(offset, 0, count - 1));
                const size_t frame = distribution.trendFirst + k;
                ImGui::BeginTooltip();
                ImGui::Text("フレーム %s", Text::FormatCount(frames.Number(frame)).c_str());
                ImGui::SameLine();
                if (std::isnan(distribution.trendY[k])) {
                    ImGui::TextColored(Theme::kTextDim, "数えていないフレーム");
                } else {
                    ImGui::Text("%s ms", Text::FormatMs(distribution.trendY[k] * 1'000'000.0).c_str());
                }
                for (const ProfileEvent& event : events.Events()) {
                    if (event.frame == frame) {
                        ImGui::TextColored(Draw::EventColor(event.group), "▼ %s: %s", event.group.c_str(), event.text.c_str());
                    }
                }
                ImGui::TextColored(Theme::kTextDim, "クリックで、このフレームを選びます。");
                ImGui::EndTooltip();
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    SelectFrame(view, frames, frame);
                    view.followLatest = false;
                }
            }
            ImPlot::EndPlot();
        }
        ImPlot::PopStyleColor(2);
    }

    void ZoneStatsView::DrawHistogram(const Histogram& histogram, const char* caption)
    {
        const float lineHeight = ImGui::GetTextLineHeight();
        const int64_t targetTime = distribution_.target;

        ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextDim);
        ImGui::TextUnformatted(caption);
        ImGui::PopStyleColor();

        const float tickHeight = lineHeight + 6.0f;
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const ImVec2 size(std::max(1.0f, ImGui::GetContentRegionAvail().x),
            std::max(lineHeight * 4.0f, ImGui::GetContentRegionAvail().y - tickHeight));
        ImGui::InvisibleButton("##histogramArea", size);
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), ImGui::GetColorU32(Theme::kField));
        drawList->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), ImGui::GetColorU32(Theme::kOutline));

        const size_t binCount = histogram.bins.size();
        const float slot = size.x / static_cast<float>(std::max<size_t>(1, binCount));
        const float bottom = pos.y + size.y - 1.0f;
        const float height = size.y - lineHeight * 1.8f;
        uint32_t most = 1;
        for (const uint32_t count : histogram.bins) {
            most = std::max(most, count);
        }
        const auto edge = [&](size_t bin) {
            return std::pow(10.0, histogram.firstDecade + static_cast<double>(bin) / kBinsPerDecade);
        };
        const auto xOf = [&](double nanoseconds) {
            const double position = (std::log10(std::max(nanoseconds, 1.0)) - histogram.firstDecade) / histogram.decades;
            return pos.x + static_cast<float>(position) * size.x;
        };
        for (size_t bin = 0; bin < binCount; ++bin) {
            const uint32_t count = histogram.bins[bin];
            if (count == 0) {
                continue;
            }
            const float barHeight = std::max(2.0f, std::sqrt(static_cast<float>(count) / static_cast<float>(most)) * height);
            const float x0 = pos.x + static_cast<float>(bin) * slot;
            const float x1 = x0 + std::max(1.0f, slot >= 4.0f ? slot - 2.0f : slot);
            const ImVec4 color = LevelColor(static_cast<int64_t>(edge(bin)), targetTime);
            drawList->AddRectFilled(ImVec2(x0, bottom - barHeight), ImVec2(x1, bottom), ImGui::GetColorU32(color));
        }

        // 目標の線
        const double target = static_cast<double>(targetTime);
        if (target > edge(0) && target < edge(binCount)) {
            const float x = xOf(target);
            for (float y = pos.y + 2.0f; y < bottom; y += 9.0f) {
                drawList->AddLine(ImVec2(x, y), ImVec2(x, std::min(y + 5.0f, bottom)), ImGui::GetColorU32(Theme::kWarm));
            }
            const std::string label = std::format("目標 {:.1f} ms", target / 1'000'000.0);
            drawList->AddText(ImVec2(x + 4.0f, pos.y + 3.0f), ImGui::GetColorU32(Theme::kWarm), label.c_str());
        }

        // いちばん長い 1 つ
        {
            const std::string label = "最大 " + Ms(static_cast<double>(histogram.max));
            const ImVec2 labelSize = ImGui::CalcTextSize(label.c_str());
            const float padding = lineHeight * 0.3f;
            const ImVec4 background = FrameLevelOf(histogram.max, targetTime) == FrameLevel::Normal ? Theme::kControl : Theme::kError;
            const float left = pos.x + size.x - labelSize.x - padding * 2.0f - 4.0f;
            const float top = pos.y + lineHeight * 1.3f;
            drawList->AddRectFilled(ImVec2(left, top), ImVec2(left + labelSize.x + padding * 2.0f, top + labelSize.y + 2.0f),
                ImGui::GetColorU32(background));
            drawList->AddText(ImVec2(left + padding, top + 1.0f), Draw::TextOn(background), label.c_str());
        }

        // 10 の累乗ごとの目盛り
        for (int k = 0; k <= histogram.decades; ++k) {
            const float x = pos.x + static_cast<float>(k) / static_cast<float>(histogram.decades) * size.x;
            drawList->AddLine(ImVec2(x, bottom), ImVec2(x, bottom + 4.0f), ImGui::GetColorU32(Theme::kTextMute));
            const std::string label = DecadeLabel(histogram.firstDecade + k);
            const float labelWidth = ImGui::CalcTextSize(label.c_str()).x;
            const float left = std::clamp(x - labelWidth * 0.5f, pos.x, pos.x + size.x - labelWidth);
            drawList->AddText(ImVec2(left, bottom + 5.0f), ImGui::GetColorU32(Theme::kTextDim), label.c_str());
        }

        if (hovered && binCount > 0) {
            const float mouseX = ImGui::GetIO().MousePos.x;
            const size_t bin = std::min(binCount - 1, static_cast<size_t>(std::max(0.0f, (mouseX - pos.x) / slot)));
            const float x0 = pos.x + static_cast<float>(bin) * slot;
            drawList->AddRectFilled(ImVec2(x0, pos.y), ImVec2(x0 + slot, bottom), ImGui::GetColorU32(Theme::WithAlpha(Theme::kText, 0.10f)));
            ImGui::SetTooltip("%s 〜 %s ms：%s %s", Text::FormatMs(edge(bin)).c_str(), Text::FormatMs(edge(bin + 1)).c_str(),
                Text::FormatCount(histogram.bins[bin]).c_str(), perFrameDistribution_ ? "フレーム" : "回");
        }
        ImGui::Dummy(ImVec2(size.x, tickHeight));
    }
}
