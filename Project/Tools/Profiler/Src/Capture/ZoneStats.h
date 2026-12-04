#pragma once

#include "Capture/FrameFilter.h"
#include "Capture/ZoneKind.h"

#include <cstdint>
#include <string>
#include <vector>

namespace tracy
{
    class Worker;
}

/// @file ZoneStats.h
/// @brief 数える範囲の中の、区間の種類ごとの回数・合計・1 フレームあたりの平均と中央値と p99・出たフレームの割合を数える（画面とコマンドで同じ物を使う）

namespace CoreEngine::Profiler
{
    /// @brief 区間の種類 1 つ分の数（数える範囲の中だけを数える）
    struct ZoneStatRow
    {
        int16_t srcloc = 0;      ///< 区間の場所の番号（名前でまとめたときは最初の場所）
        std::string name;        ///< 区間の名前
        std::string file;        ///< 場所のファイル（フルパス）
        std::string location;    ///< 場所（ファイル名:行）
        uint32_t line = 0;
        ZoneKind kind = ZoneKind::Other;
        uint64_t count = 0;
        int64_t total = 0;       ///< 合計（ナノ秒）
        int64_t max = 0;         ///< いちばん長い 1 回（ナノ秒）
        double mean = 0.0;       ///< 1 回あたり（ナノ秒）
        double perFrame = 0.0;   ///< 1 フレームあたりの平均（合計を数えるフレームの数で割る・ナノ秒）
        double median = 0.0;     ///< 1 フレームあたりの中央値（出なかったフレームは 0 として並べる・ナノ秒）
        double p99 = 0.0;        ///< 1 フレームあたりの、100 フレームに 1 回の重さ（ナノ秒）
        uint64_t frames = 0;     ///< 出てきたフレームの数
        double frameShare = 0.0; ///< 数えるフレームのうち、出てきたフレームの割合（0〜1）
        double stddev = 0.0;     ///< 1 回ごとのばらつき（標準偏差・ナノ秒）
    };

    /// @brief 数え方
    struct ZoneStatsOptions
    {
        bool cpu = true;          ///< CPU の区間を数える
        bool gpu = true;          ///< GPU の区間を数える
        bool groupByName = false; ///< 名前が同じ区間は場所が違っても 1 行にまとめる（版の違う記録を比べるとき）
    };

    /// @brief 鍵をかけた受け取り役から、数える範囲の中で始まった区間を数える
    /// @param cpuRows CPU の行の入れ先（options.cpu のときだけ書き直す）
    /// @param gpuRows GPU の行の入れ先（options.gpu のときだけ書き直す。種類は全部「描画」）
    void CountZoneStats(const tracy::Worker& worker, const FrameSnapshot& frames, const FrameFilter& filter, const ZoneStatsOptions& options,
        std::vector<ZoneStatRow>& cpuRows, std::vector<ZoneStatRow>& gpuRows);

    /// @brief 1 フレームあたりの平均の長い順に並べる
    void SortByPerFrame(std::vector<ZoneStatRow>& rows);
}
