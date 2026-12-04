#include "Capture/ReportWriter.h"

#include "Text/TextFormat.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <string_view>

namespace CoreEngine::Profiler
{
    namespace
    {
        /// @brief 表の欄に入れられる文字にする（| を逃がし、改行を空白にする）
        std::string Cell(std::string_view text)
        {
            std::string out;
            out.reserve(text.size());
            for (const char c : text) {
                if (c == '|') {
                    out += "\\|";
                } else if (c == '\r' || c == '\n') {
                    out += ' ';
                } else {
                    out += c;
                }
            }
            return out.empty() ? std::string("—") : out;
        }

        std::string Ms(double nanoseconds)
        {
            return Text::FormatMs(nanoseconds) + " ms";
        }

        std::string Share(double share)
        {
            return std::format("{:.0f} %", share * 100.0);
        }

        /// @brief 記録の 1 行（ファイル名・exe・始めた時刻・長さ・フレームの数）
        std::string SourceLine(const std::string& source, const RecordInfo& info)
        {
            std::string detail;
            const auto add = [&detail](const std::string& part) {
                if (!part.empty()) {
                    detail += (detail.empty() ? "" : "・") + part;
                }
            };
            add(info.program);
            add(CaptureTimeText(info.captureTime));
            add("記録 " + Text::FormatClock(info.span));
            add(Text::FormatCount(info.frameCount) + " フレーム");
            return std::format("{}（{}）", source, detail);
        }

        void WriteZoneTable(std::string& out, const char* title, std::vector<ZoneStatRow> rows, size_t counted, bool gpu)
        {
            if (rows.empty()) {
                return;
            }
            SortByPerFrame(rows);
            const size_t shown = std::min(rows.size(), kReportZoneLimit);
            out += std::format("\n## {}（1 フレームあたりの平均の上位 {}）\n\n", title, shown);
            out += gpu ? "| 区間 | 平均（ms） | 中央値（ms） | p99（ms） | 回／フレーム | 場所 |\n|---|---:|---:|---:|---:|---|\n"
                       : "| 区間 | 種類 | 平均（ms） | 中央値（ms） | p99（ms） | 回／フレーム | 場所 |\n|---|---|---:|---:|---:|---:|---|\n";
            const double frames = counted > 0 ? static_cast<double>(counted) : 1.0;
            for (size_t i = 0; i < shown; ++i) {
                const ZoneStatRow& row = rows[i];
                out += "| " + Cell(row.name) + " | ";
                if (!gpu) {
                    out += std::string(ZoneKindLabel(row.kind)) + " | ";
                }
                out += std::format("{} | {} | {} | {:.2f} | {} |\n", Text::FormatMs(row.perFrame), Text::FormatMs(row.median),
                    Text::FormatMs(row.p99), static_cast<double>(row.count) / frames, Cell(row.location));
            }
        }

        std::string CompareCell(bool has, double value)
        {
            return has ? Text::FormatMs(value) : std::string("—");
        }

        void WriteCompareTable(std::string& out, const char* title, const std::vector<CompareRow>& rows, bool gpu)
        {
            std::vector<const CompareRow*> list;
            for (const CompareRow& row : rows) {
                if (row.gpu == gpu) {
                    list.push_back(&row);
                }
            }
            if (list.empty()) {
                return;
            }
            const size_t shown = std::min(list.size(), kCompareZoneLimit);
            out += std::format("\n### {}\n\n", title);
            out += "| 区間 | 前 中央値（ms） | 後 中央値（ms） | 前 平均（ms） | 後 平均（ms） | 差（ms） | 差 |\n|---|---:|---:|---:|---:|---:|---:|\n";
            for (size_t i = 0; i < shown; ++i) {
                const CompareRow& row = *list[i];
                std::string percent;
                if (!row.hasBefore) {
                    percent = "後だけ";
                } else if (!row.hasAfter) {
                    percent = "前だけ";
                } else {
                    percent = SignedPercent(row.DiffPercent());
                }
                out += std::format("| {} | {} | {} | {} | {} | {} | {} |\n", Cell(row.name), CompareCell(row.hasBefore, row.beforeMedian),
                    CompareCell(row.hasAfter, row.afterMedian), CompareCell(row.hasBefore, row.beforeMean),
                    CompareCell(row.hasAfter, row.afterMean), SignedMs(row.DiffMean()), percent);
            }
            if (list.size() > shown) {
                out += std::format("\nほかの {} 区間は差が小さいので省きました。\n", Text::FormatCount(list.size() - shown));
            }
        }

        /// @brief 比べる表の 1 行（前・後・差）
        void CompareLine(std::string& out, const char* label, double before, double after, bool valid)
        {
            if (!valid) {
                return;
            }
            const double percent = before > 0.0 ? (after - before) / before * 100.0 : std::nan("");
            out += std::format("| {} | {} | {} | {}（{}） |\n", label, Ms(before), Ms(after), SignedMs(after - before) + " ms", SignedPercent(percent));
        }
    }

    std::string SecondsText(int64_t nanoseconds)
    {
        return std::format("{:.1f} 秒", static_cast<double>(nanoseconds) / 1e9);
    }

    std::string SignedMs(double nanoseconds)
    {
        return (nanoseconds < 0.0 ? "-" : "+") + Text::FormatMs(std::abs(nanoseconds));
    }

    std::string SignedPercent(double percent)
    {
        if (std::isnan(percent)) {
            return "—";
        }
        return std::format("{}{:.0f} %", percent < 0.0 ? "-" : "+", std::abs(percent));
    }

    bool WriteTextFile(const std::string& path, const std::string& text)
    {
        std::ofstream file(std::filesystem::path(Text::ToWide(path)), std::ios::binary | std::ios::trunc);
        if (!file) {
            return false;
        }
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
        return static_cast<bool>(file);
    }

    namespace
    {
        /// @brief GPU のクロックと前面だった割合を、フレームの表の行にする
        void AppendPlotRows(std::string& out, const PlotSummary& plots)
        {
            if (plots.hasCoreClock) {
                out += std::format("| GPU のコアのクロックの中央値 | {:.0f} MHz |\n", plots.coreClockMedian);
            }
            if (plots.hasMemoryClock) {
                out += std::format("| GPU のメモリのクロックの中央値 | {:.0f} MHz |\n", plots.memoryClockMedian);
            }
            if (plots.hasForeground && plots.sampledFrames > 0) {
                out += std::format("| エディタが前面だった割合 | {} |\n", Share(plots.ForegroundShare()));
            }
        }
    }

    std::string WriteReportMarkdown(const ReportInput& input)
    {
        const RecordInfo& info = *input.info;
        const FrameSummary& summary = *input.summary;
        std::string out = "# CoreEngine Profiler の集計\n\n## 記録\n\n";
        out += "- 記録: " + SourceLine(input.source, info) + "\n";
        const std::vector<std::string> lines = RecordInfoLines(info);
        if (lines.empty()) {
            out += "- 記録の情報: エンジンが送っていない記録（v0.129.0 より前）\n";
        }
        for (const std::string& line : lines) {
            out += "- " + line + "\n";
        }
        out += "- 範囲: " + input.rangeText + "\n";

        out += std::format("\n## フレーム（{} フレーム）\n\n| 項目 | 値 |\n|---|---:|\n", Text::FormatCount(summary.counted));
        if (summary.counted > 0) {
            out += std::format("| 中央値 | {} |\n| p99 | {} |\n| 最大 | {}（フレーム {}） |\n| 平均 | {} |\n", Ms(summary.median),
                Ms(summary.p99), Ms(static_cast<double>(summary.max)), Text::FormatCount(summary.maxFrameNumber), Ms(summary.mean));
            if (summary.waitFrames > 0) {
                out += std::format("| 仕事の中央値 | {} |\n| 待ちの中央値 | {} |\n| 待ちの割合 | {} |\n", Ms(summary.workMedian),
                    Ms(summary.waitMedian), Share(summary.waitShare));
            }
            if (summary.hasGpu) {
                out += std::format("| GPU のパスの合計（1 フレームあたり） | {} |\n", Ms(summary.gpuPerFrame));
            }
            if (input.plots) {
                AppendPlotRows(out, *input.plots);
            }
        }

        if (input.diagnosis && !input.diagnosis->empty()) {
            out += "\n## 診断\n\n";
            for (const Diagnosis& item : *input.diagnosis) {
                out += item.level == DiagnosisLevel::Warning ? "- **" + item.text + "**" : "- " + item.text;
                out += " — " + item.detail + "\n";
            }
        }

        if (input.cpu) {
            WriteZoneTable(out, "重い区間（CPU）", *input.cpu, summary.counted, false);
        }
        if (input.gpu) {
            WriteZoneTable(out, "重い区間（GPU）", *input.gpu, summary.counted, true);
        }

        if (input.heavy && !input.heavy->empty()) {
            const size_t shown = std::min(input.heavy->size(), kReportHeavyLimit);
            out += std::format("\n## 重いフレーム（上位 {}）\n\n", shown);
            out += "| フレーム | 時刻 | 時間（ms） | 仕事（ms） | 待ち（ms） | いちばん長かった区間 | いちばん長かった GPU のパス | 出来事 |\n";
            out += "|---:|---:|---:|---:|---:|---|---|---|\n";
            for (size_t i = 0; i < shown; ++i) {
                const HeavyFrame& heavy = (*input.heavy)[i];
                std::string events;
                for (const std::string& event : heavy.events) {
                    events += (events.empty() ? "" : "・") + event;
                }
                out += std::format("| {} | {} | {} | {} | {} | {} | {} | {} |\n", Text::FormatCount(heavy.number), SecondsText(heavy.time),
                    Text::FormatMs(static_cast<double>(heavy.duration)), Text::FormatMs(static_cast<double>(heavy.Work())),
                    heavy.wait < 0 ? std::string("—") : Text::FormatMs(static_cast<double>(heavy.wait)),
                    heavy.zone.empty() ? std::string("—") : Cell(std::format("{}（{} ms）", heavy.zone, Text::FormatMs(static_cast<double>(heavy.zoneSelf)))),
                    heavy.gpuPass.empty() ? std::string("—") : Cell(std::format("{}（{} ms）", heavy.gpuPass, Text::FormatMs(static_cast<double>(heavy.gpuTime)))),
                    Cell(events));
            }
        }
        return out;
    }

    std::string WriteCompareMarkdown(const CompareSide& before, const CompareSide& after, const std::vector<CompareRow>& rows)
    {
        std::string out = "# CoreEngine Profiler の比較\n\n| 項目 | 前 | 後 |\n|---|---|---|\n";
        const auto line = [&out](const char* label, const std::string& a, const std::string& b) {
            if (a.empty() && b.empty()) {
                return;
            }
            out += std::format("| {} | {} | {} |\n", label, Cell(a), Cell(b));
        };
        const auto engine = [](const RecordInfo& info) {
            return info.version.empty() ? std::string() : std::format("v{}（{}）", info.version, info.configuration);
        };
        line("記録", SourceLine(before.label, before.info), SourceLine(after.label, after.info));
        line("エンジン", engine(before.info), engine(after.info));
        line("プロジェクト", before.info.project, after.info.project);
        line("シーン", before.info.scene, after.info.scene);
        line("画面", before.info.screen, after.info.screen);
        line("GPU", before.info.gpu, after.info.gpu);
        line("範囲", before.rangeText, after.rangeText);

        const std::vector<std::string> differences = CompareConditions(before, after);
        if (!differences.empty()) {
            out += "\n**条件が違います**：";
            for (size_t i = 0; i < differences.size(); ++i) {
                out += (i == 0 ? "" : "。") + differences[i];
            }
            out += "。\n";
        }

        const FrameSummary& a = before.summary;
        const FrameSummary& b = after.summary;
        out += "\n## フレーム\n\n| 項目 | 前 | 後 | 差 |\n|---|---:|---:|---:|\n";
        const bool frames = a.counted > 0 && b.counted > 0;
        CompareLine(out, "フレームの中央値", a.median, b.median, frames);
        CompareLine(out, "フレームの p99", a.p99, b.p99, frames);
        CompareLine(out, "フレームの平均", a.mean, b.mean, frames);
        const bool waits = a.waitFrames > 0 && b.waitFrames > 0;
        CompareLine(out, "仕事の中央値", a.workMedian, b.workMedian, waits);
        CompareLine(out, "待ちの中央値", a.waitMedian, b.waitMedian, waits);
        if (waits) {
            out += std::format("| 待ちの割合 | {} | {} | {:+.0f} ポイント |\n", Share(a.waitShare), Share(b.waitShare),
                (b.waitShare - a.waitShare) * 100.0);
        }
        CompareLine(out, "GPU のパスの合計（1 フレームあたり）", a.gpuPerFrame, b.gpuPerFrame, a.hasGpu && b.hasGpu);
        const PlotSummary& pa = before.plots;
        const PlotSummary& pb = after.plots;
        if (pa.hasCoreClock && pb.hasCoreClock) {
            out += std::format("| GPU のコアのクロックの中央値 | {:.0f} MHz | {:.0f} MHz | {:+.0f} MHz |\n", pa.coreClockMedian, pb.coreClockMedian,
                pb.coreClockMedian - pa.coreClockMedian);
        }
        if (pa.hasMemoryClock && pb.hasMemoryClock) {
            out += std::format("| GPU のメモリのクロックの中央値 | {:.0f} MHz | {:.0f} MHz | {:+.0f} MHz |\n", pa.memoryClockMedian, pb.memoryClockMedian,
                pb.memoryClockMedian - pa.memoryClockMedian);
        }
        if (pa.hasForeground && pb.hasForeground && pa.sampledFrames > 0 && pb.sampledFrames > 0) {
            out += std::format("| エディタが前面だった割合 | {} | {} | {:+.0f} ポイント |\n", Share(pa.ForegroundShare()), Share(pb.ForegroundShare()),
                (pb.ForegroundShare() - pa.ForegroundShare()) * 100.0);
        }

        out += "\n## 区間（1 フレームあたりの平均の差の大きい順）\n";
        WriteCompareTable(out, "CPU", rows, false);
        WriteCompareTable(out, "GPU", rows, true);
        out += std::format("\n> {}。\n", kThermalNote);
        return out;
    }
}
