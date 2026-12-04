#pragma once

#include "Capture/CompareData.h"
#include "Capture/RangeAnalysis.h"
#include "Capture/RecordInfo.h"
#include "Capture/ZoneStats.h"

#include <cstddef>
#include <string>
#include <vector>

/// @file ReportWriter.h
/// @brief 集計と、2 つの記録の比べを Markdown の文にする（画面の書き出しとコマンドで同じ物を使う）

namespace CoreEngine::Profiler
{
    /// @brief 集計に載せる区間の数（CPU と GPU のそれぞれ）
    inline constexpr size_t kReportZoneLimit = 15;

    /// @brief 集計に載せる重いフレームの数
    inline constexpr size_t kReportHeavyLimit = 10;

    /// @brief 比べた結果に載せる区間の数（CPU と GPU のそれぞれ）
    inline constexpr size_t kCompareZoneLimit = 30;

    /// @brief 集計の中身（指す先は書く間だけ生きていればよい）
    struct ReportInput
    {
        std::string source;                              ///< 記録のファイル名か「受け取った記録」
        const RecordInfo* info = nullptr;
        std::string rangeText;
        const FrameSummary* summary = nullptr;
        const PlotSummary* plots = nullptr;              ///< GPU のクロックと前面だった割合（無ければ空）
        const std::vector<Diagnosis>* diagnosis = nullptr;
        const std::vector<ZoneStatRow>* cpu = nullptr;   ///< 区間の場所ごとの行（並びはどれでもよい）
        const std::vector<ZoneStatRow>* gpu = nullptr;
        const std::vector<HeavyFrame>* heavy = nullptr;  ///< 長い順
    };

    /// @brief 集計の Markdown
    std::string WriteReportMarkdown(const ReportInput& input);

    /// @brief 2 つの記録の比べの Markdown
    std::string WriteCompareMarkdown(const CompareSide& before, const CompareSide& after, const std::vector<CompareRow>& rows);

    /// @brief 記録の始まりからの時刻の文字（36.2 秒）
    std::string SecondsText(int64_t nanoseconds);

    /// @brief 符号つきのミリ秒（+0.12・-1.5）
    std::string SignedMs(double nanoseconds);

    /// @brief 符号つきの割合（+12 %）。NaN なら「—」
    std::string SignedPercent(double percent);

    /// @brief UTF-8 の文をファイルへ書く（path は UTF-8）
    /// @return 書けたら true
    bool WriteTextFile(const std::string& path, const std::string& text);
}
