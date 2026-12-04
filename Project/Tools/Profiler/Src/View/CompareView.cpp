#include "View/CompareView.h"

#include "Capture/RangeAnalysis.h"
#include "Capture/ReportWriter.h"
#include "Editor/ImGui/EditorTheme.h"
#include "Text/TextFormat.h"
#include "TracyWorker.hpp"
#include "View/DrawHelpers.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace CoreEngine::Profiler
{
    namespace
    {
        namespace Theme = CoreEngine::Editor::Theme;

        /// @brief 受け取りの最中に今の記録を数え直す間隔（秒）
        constexpr double kLiveCountInterval = 1.0;

        enum Column : int
        {
            kColumnName,
            kColumnSide,
            kColumnBeforeMedian,
            kColumnAfterMedian,
            kColumnBeforeMean,
            kColumnAfterMean,
            kColumnDiff,
            kColumnPercent,
            kColumnNum,
        };

        /// @brief 差の色（遅くなったら橙、速くなったら緑。ごく小さい差はふつうの字）
        ImVec4 DiffColor(double diff, double base)
        {
            const double limit = std::max(20'000.0, base * 0.02);
            if (diff > limit) {
                return Theme::kWarm;
            }
            if (diff < -limit) {
                return Theme::kOk;
            }
            return Theme::kTextDim;
        }

        std::string EngineText(const RecordInfo& info)
        {
            return info.version.empty() ? std::string() : std::format("v{}（{}）", info.version, info.configuration);
        }

        std::string RecordText(const CompareSide& side)
        {
            std::string text = side.label;
            const std::string time = CaptureTimeText(side.info.captureTime);
            if (!time.empty()) {
                text += "・" + time;
            }
            text += "・" + Text::FormatCount(side.info.frameCount) + " フレーム";
            return text;
        }
    }

    void CompareView::Open(const std::string& path)
    {
        if (IsLoading()) {
            return;
        }
        fileName_ = std::string(Text::FileName(path));
        session_ = std::make_unique<CaptureSession>();
        seenGeneration_ = 0;
        session_->Open(path);
    }

    void CompareView::Close()
    {
        if (IsLoading()) {
            return;
        }
        session_.reset();
        fileName_.clear();
        frames_.Reset();
        events_.Reset();
        sources_.Reset();
        copied_ = false;
        other_ = CompareSide{};
        rows_.clear();
        visible_.clear();
        rowsDirty_ = true;
        otherDirty_ = true;
    }

    void CompareView::Update()
    {
        if (!session_) {
            return;
        }
        session_->Update();
        if (session_->Generation() != seenGeneration_) {
            seenGeneration_ = session_->Generation();
            frames_.Reset();
            events_.Reset();
            sources_.Reset();
            plots_.Reset();
            copied_ = false;
            other_ = CompareSide{};
            otherDirty_ = true;
            rowsDirty_ = true;
        }
        if (session_->State() == SessionState::File && otherDirty_) {
            session_->Read([&](const tracy::Worker& worker) {
                if (!worker.AreSourceLocationZonesReady() || !worker.AreGpuSourceLocationZonesReady()) {
                    return;
                }
                if (!copied_) {
                    CopyWholeRecord(worker, frames_, events_, sources_);
                    plots_.Update(worker);
                    copied_ = true;
                    fromSeconds_ = 0.0f;
                    toSeconds_ = static_cast<float>(static_cast<double>(worker.GetLastTime() - worker.GetFirstTime()) / 1e9);
                }
                RangeSpec spec;
                spec.afterLoading = rangeMode_ == 1;
                if (rangeMode_ == 2) {
                    spec.fromSeconds = fromSeconds_;
                    spec.toSeconds = toSeconds_;
                }
                spec.includeLoading = includeLoading_;
                const FrameFilter filter = MakeFilter(worker, frames_, events_, spec);
                CompareSide side;
                side.label = fileName_;
                BuildCompareSide(worker, frames_, sources_, events_, plots_, filter, side);
                other_ = std::move(side);
                otherDirty_ = false;
                rowsDirty_ = true;
            });
        }
        if (rowsDirty_ && IsReady()) {
            rows_ = CompareZones(Before(), After());
            rowsDirty_ = false;
            visible_.clear();
        }
    }

    void CompareView::UpdateCurrent(const tracy::Worker& worker, FrameSnapshot& frames, SourceInfoCache& sources, const EventTrack& events,
        const PlotTrack& plots, const FrameFilter& filter, const std::string& label, bool live, double now)
    {
        if (!worker.AreSourceLocationZonesReady()) {
            return;
        }
        const bool changed = !currentCounted_ || currentVersion_ != filter.version || currentFirst_ != filter.first;
        const bool grown = currentLast_ != filter.last;
        bool count = changed;
        if (!count && grown) {
            count = !live || lastCurrentCount_ < 0.0 || now - lastCurrentCount_ >= kLiveCountInterval;
        }
        if (!count) {
            return;
        }
        CompareSide side;
        side.label = label;
        BuildCompareSide(worker, frames, sources, events, plots, filter, side);
        current_ = std::move(side);
        currentCounted_ = true;
        currentVersion_ = filter.version;
        currentFirst_ = filter.first;
        currentLast_ = filter.last;
        lastCurrentCount_ = now;
        rowsDirty_ = true;
    }

    std::string CompareView::Markdown() const
    {
        if (!IsReady()) {
            return {};
        }
        return WriteCompareMarkdown(Before(), After(), rows_);
    }

    void CompareView::Draw(bool& openRequested, bool& exportRequested)
    {
        const float em = ImGui::GetTextLineHeight();
        if (session_ && !session_->Notice().empty() && session_->NoticeLevelOf() != NoticeLevel::Info) {
            ImGui::PushStyleColor(ImGuiCol_Text, session_->NoticeLevelOf() == NoticeLevel::Error ? Theme::kError : Theme::kWarn);
            ImGui::TextUnformatted(session_->Notice().c_str());
            ImGui::PopStyleColor();
            ImGui::Spacing();
        }
        if (IsLoading() || (session_ && session_->State() == SessionState::File && !other_.valid)) {
            ImGui::TextDisabled("比べる記録（%s）を読み込んでいます…", fileName_.c_str());
            return;
        }
        if (!session_ || session_->State() != SessionState::File) {
            ImGui::PushStyleColor(ImGuiCol_Text, Theme::kTextDim);
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + em * 50.0f);
            ImGui::TextUnformatted("保存した記録（.tracy）をもう 1 つ開き、今の記録と区間の名前で突き合わせて、1 フレームあたりの時間の差を並べます。");
            ImGui::TextUnformatted("開いた記録は「前」、今の記録は「後」になります（入れ替えられます）。変える前に測った記録を開くと、変えた効き目が分かります。");
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
            ImGui::Spacing();
            if (Draw::AccentButton("比べる記録を開く…")) {
                openRequested = true;
            }
            ImGui::Spacing();
            ImGui::TextDisabled("%s。", kThermalNote);
            return;
        }

        DrawHeader(exportRequested);
        if (!current_.valid) {
            ImGui::TextDisabled("今の記録を数えています…");
            return;
        }
        ImGui::Spacing();
        DrawFrameTable();
        ImGui::Spacing();
        const float noteHeight = ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
        DrawZoneTable(std::max(em * 6.0f, ImGui::GetContentRegionAvail().y - noteHeight));
        ImGui::TextDisabled("%s。", kThermalNote);
    }

    void CompareView::DrawHeader(bool& exportRequested)
    {
        const CompareSide& before = Before();
        const CompareSide& after = After();
        const ImGuiTableFlags flags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings;
        if (ImGui::BeginTable("##compareInfo", 3, flags)) {
            const float em = ImGui::GetTextLineHeight();
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, em * 6.0f);
            ImGui::TableSetupColumn(otherIsBefore_ ? "前（比べる記録）" : "前（今の記録）", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn(otherIsBefore_ ? "後（今の記録）" : "後（比べる記録）", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableHeadersRow();
            const auto row = [](const char* label, const std::string& a, const std::string& b) {
                if (a.empty() && b.empty()) {
                    return;
                }
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextDisabled("%s", label);
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(a.empty() ? "—" : a.c_str());
                ImGui::TableSetColumnIndex(2);
                ImGui::TextUnformatted(b.empty() ? "—" : b.c_str());
            };
            row("記録", RecordText(before), current_.valid ? RecordText(after) : std::string());
            row("エンジン", EngineText(before.info), EngineText(after.info));
            row("シーン", before.info.scene, after.info.scene);
            row("画面", before.info.screen, after.info.screen);
            row("GPU", before.info.gpu, after.info.gpu);
            row("範囲", before.rangeText, after.rangeText);
            ImGui::EndTable();
        }

        DrawRangeControls();

        ImGui::SameLine();
        if (ImGui::Button("前と後を入れ替える")) {
            otherIsBefore_ = !otherIsBefore_;
            rowsDirty_ = true;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!IsReady());
        if (ImGui::Button("書き出す…")) {
            exportRequested = true;
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort)) {
            ImGui::SetTooltip("比べた結果を Markdown で保存し、同じ文をクリップボードへも写します。");
        }
        ImGui::SameLine();
        if (ImGui::Button("閉じる")) {
            Close();
            return;
        }

        if (current_.valid) {
            const std::vector<std::string> differences = CompareConditions(Before(), After());
            for (const std::string& difference : differences) {
                ImGui::PushStyleColor(ImGuiCol_Text, Theme::kWarn);
                ImGui::TextUnformatted(("▲ " + difference + "。数字の差は変えたこと以外からも出ます").c_str());
                ImGui::PopStyleColor();
            }
        }
    }

    void CompareView::DrawRangeControls()
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("比べる記録の範囲");
        ImGui::SameLine();
        bool changed = false;
        changed |= ImGui::RadioButton("全体", &rangeMode_, 0);
        ImGui::SameLine();
        changed |= ImGui::RadioButton("読み込みの後から全部", &rangeMode_, 1);
        ImGui::SameLine();
        changed |= ImGui::RadioButton("秒で選ぶ", &rangeMode_, 2);
        if (rangeMode_ == 2) {
            const float width = ImGui::GetTextLineHeight() * 4.5f;
            ImGui::SameLine();
            ImGui::SetNextItemWidth(width);
            ImGui::InputFloat("〜##from", &fromSeconds_, 0.0f, 0.0f, "%.1f");
            changed |= ImGui::IsItemDeactivatedAfterEdit();
            ImGui::SameLine();
            ImGui::SetNextItemWidth(width);
            ImGui::InputFloat("秒##to", &toSeconds_, 0.0f, 0.0f, "%.1f");
            changed |= ImGui::IsItemDeactivatedAfterEdit();
        }
        ImGui::SameLine();
        changed |= ImGui::Checkbox("読み込み中も数える", &includeLoading_);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
            ImGui::SetTooltip("今の記録の範囲は、フレームの帯の「数える範囲」で選びます。");
        }
        if (changed) {
            fromSeconds_ = std::max(0.0f, fromSeconds_);
            toSeconds_ = std::max(fromSeconds_, toSeconds_);
            otherDirty_ = true;
        }
    }

    void CompareView::DrawFrameTable()
    {
        const FrameSummary& a = Before().summary;
        const FrameSummary& b = After().summary;
        const ImGuiTableFlags flags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings;
        if (!ImGui::BeginTable("##compareFrames", 4, flags)) {
            return;
        }
        const float em = ImGui::GetTextLineHeight();
        ImGui::TableSetupColumn("フレーム", ImGuiTableColumnFlags_WidthFixed, em * 14.0f);
        ImGui::TableSetupColumn("前", ImGuiTableColumnFlags_WidthFixed, em * 6.0f);
        ImGui::TableSetupColumn("後", ImGuiTableColumnFlags_WidthFixed, em * 6.0f);
        ImGui::TableSetupColumn("差", ImGuiTableColumnFlags_WidthFixed, em * 10.0f);
        ImGui::TableHeadersRow();
        const auto line = [](const char* label, double before, double after, bool valid) {
            if (!valid) {
                return;
            }
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(label);
            ImGui::TableSetColumnIndex(1);
            Draw::TextRight((Text::FormatMs(before) + " ms").c_str(), Theme::kText);
            ImGui::TableSetColumnIndex(2);
            Draw::TextRight((Text::FormatMs(after) + " ms").c_str(), Theme::kText);
            ImGui::TableSetColumnIndex(3);
            const double percent = before > 0.0 ? (after - before) / before * 100.0 : std::nan("");
            Draw::TextRight(std::format("{} ms（{}）", SignedMs(after - before), SignedPercent(percent)).c_str(), DiffColor(after - before, before));
        };
        const bool frames = a.counted > 0 && b.counted > 0;
        line("フレームの中央値", a.median, b.median, frames);
        line("フレームの p99", a.p99, b.p99, frames);
        line("フレームの平均", a.mean, b.mean, frames);
        const bool waits = a.waitFrames > 0 && b.waitFrames > 0;
        line("仕事の中央値", a.workMedian, b.workMedian, waits);
        line("待ちの中央値", a.waitMedian, b.waitMedian, waits);
        if (waits) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted("待ちの割合");
            ImGui::TableSetColumnIndex(1);
            Draw::TextRight(std::format("{:.0f} %", a.waitShare * 100.0).c_str(), Theme::kText);
            ImGui::TableSetColumnIndex(2);
            Draw::TextRight(std::format("{:.0f} %", b.waitShare * 100.0).c_str(), Theme::kText);
            ImGui::TableSetColumnIndex(3);
            Draw::TextRight(std::format("{:+.0f} ポイント", (b.waitShare - a.waitShare) * 100.0).c_str(), Theme::kTextDim);
        }
        line("GPU のパスの合計", a.gpuPerFrame, b.gpuPerFrame, a.hasGpu && b.hasGpu);

        const PlotSummary& pa = Before().plots;
        const PlotSummary& pb = After().plots;
        const auto textLine = [](const char* label, const std::string& before, const std::string& after, const std::string& diff) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(label);
            ImGui::TableSetColumnIndex(1);
            Draw::TextRight(before.c_str(), Theme::kText);
            ImGui::TableSetColumnIndex(2);
            Draw::TextRight(after.c_str(), Theme::kText);
            ImGui::TableSetColumnIndex(3);
            Draw::TextRight(diff.c_str(), Theme::kTextDim);
        };
        if (pa.hasCoreClock && pb.hasCoreClock) {
            textLine("GPU のコアのクロック", std::format("{:.0f} MHz", pa.coreClockMedian), std::format("{:.0f} MHz", pb.coreClockMedian),
                std::format("{:+.0f} MHz", pb.coreClockMedian - pa.coreClockMedian));
        }
        if (pa.hasMemoryClock && pb.hasMemoryClock) {
            textLine("GPU のメモリのクロック", std::format("{:.0f} MHz", pa.memoryClockMedian), std::format("{:.0f} MHz", pb.memoryClockMedian),
                std::format("{:+.0f} MHz", pb.memoryClockMedian - pa.memoryClockMedian));
        }
        if (pa.hasForeground && pb.hasForeground && pa.sampledFrames > 0 && pb.sampledFrames > 0) {
            textLine("エディタが前面だった割合", std::format("{:.0f} %", pa.ForegroundShare() * 100.0), std::format("{:.0f} %", pb.ForegroundShare() * 100.0),
                std::format("{:+.0f} ポイント", (pb.ForegroundShare() - pa.ForegroundShare()) * 100.0));
        }
        ImGui::EndTable();
    }

    void CompareView::DrawZoneTable(float height)
    {
        bool filterChanged = false;
        if (Draw::ToggleButton("CPU と GPU", show_ == 0)) {
            show_ = 0;
            filterChanged = true;
        }
        ImGui::SameLine();
        if (Draw::ToggleButton("CPU", show_ == 1)) {
            show_ = 1;
            filterChanged = true;
        }
        ImGui::SameLine();
        if (Draw::ToggleButton("GPU", show_ == 2)) {
            show_ = 2;
            filterChanged = true;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetTextLineHeight() * 14.0f);
        filterChanged |= ImGui::InputTextWithHint("##compareFilter", "名前で絞り込む", nameFilter_, sizeof(nameFilter_));
        ImGui::SameLine();
        ImGui::TextDisabled("1 フレームあたりの時間。平均の差の大きい順");

        if (filterChanged || visible_.empty()) {
            visible_.clear();
            for (const CompareRow& row : rows_) {
                if ((show_ == 1 && row.gpu) || (show_ == 2 && !row.gpu)) {
                    continue;
                }
                if (nameFilter_[0] != '\0' && !Text::ContainsIgnoreCase(row.name, nameFilter_)) {
                    continue;
                }
                visible_.push_back(&row);
            }
        }

        const ImGuiTableFlags flags = ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg
            | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
        height = std::max(height - ImGui::GetFrameHeightWithSpacing(), ImGui::GetTextLineHeight() * 4.0f);
        if (!ImGui::BeginTable("##compareZones", kColumnNum, flags, ImVec2(0.0f, height))) {
            return;
        }
        const float em = ImGui::GetTextLineHeight();
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("区間", ImGuiTableColumnFlags_WidthStretch, 0.0f, kColumnName);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, em * 2.5f, kColumnSide);
        ImGui::TableSetupColumn("前 中央値", ImGuiTableColumnFlags_WidthFixed, em * 5.0f, kColumnBeforeMedian);
        ImGui::TableSetupColumn("後 中央値", ImGuiTableColumnFlags_WidthFixed, em * 5.0f, kColumnAfterMedian);
        ImGui::TableSetupColumn("前 平均", ImGuiTableColumnFlags_WidthFixed, em * 5.0f, kColumnBeforeMean);
        ImGui::TableSetupColumn("後 平均", ImGuiTableColumnFlags_WidthFixed, em * 5.0f, kColumnAfterMean);
        ImGui::TableSetupColumn("差（ms）", ImGuiTableColumnFlags_WidthFixed, em * 5.0f, kColumnDiff);
        ImGui::TableSetupColumn("差", ImGuiTableColumnFlags_WidthFixed, em * 4.5f, kColumnPercent);
        ImGui::TableHeadersRow();

        const auto value = [](bool has, double time) {
            if (has) {
                Draw::TextRight(Text::FormatMs(time).c_str(), Theme::kText);
            } else {
                Draw::TextRight("—", Theme::kTextMute);
            }
        };
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(visible_.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const CompareRow& row = *visible_[static_cast<size_t>(i)];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(kColumnName);
                ImGui::TextUnformatted(row.name.c_str());
                ImGui::TableSetColumnIndex(kColumnSide);
                ImGui::TextDisabled("%s", row.gpu ? "GPU" : "CPU");
                ImGui::TableSetColumnIndex(kColumnBeforeMedian);
                value(row.hasBefore, row.beforeMedian);
                ImGui::TableSetColumnIndex(kColumnAfterMedian);
                value(row.hasAfter, row.afterMedian);
                ImGui::TableSetColumnIndex(kColumnBeforeMean);
                value(row.hasBefore, row.beforeMean);
                ImGui::TableSetColumnIndex(kColumnAfterMean);
                value(row.hasAfter, row.afterMean);
                ImGui::TableSetColumnIndex(kColumnDiff);
                Draw::TextRight(SignedMs(row.DiffMean()).c_str(), DiffColor(row.DiffMean(), std::max(row.beforeMean, row.afterMean)));
                ImGui::TableSetColumnIndex(kColumnPercent);
                if (!row.hasBefore) {
                    Draw::TextRight("後だけ", Theme::kTextDim);
                } else if (!row.hasAfter) {
                    Draw::TextRight("前だけ", Theme::kTextDim);
                } else {
                    Draw::TextRight(SignedPercent(row.DiffPercent()).c_str(), DiffColor(row.DiffMean(), row.beforeMean));
                }
            }
        }
        ImGui::EndTable();
    }
}
