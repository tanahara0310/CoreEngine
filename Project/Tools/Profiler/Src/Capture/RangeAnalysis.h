#pragma once

#include "Capture/FrameFilter.h"
#include "Capture/PlotTrack.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace tracy
{
    class Worker;
}

/// @file RangeAnalysis.h
/// @brief 数える範囲のフレームのまとめ（中央値・p99・仕事と待ち・GPU の合計・引っかかり）、重いフレームの一覧、診断の文、範囲の決め方

namespace CoreEngine::Profiler
{
    class EventTrack;
    class SourceInfoCache;
    struct RecordInfo;

    /// @brief 重いフレームの一覧に残す数
    inline constexpr size_t kHeavyFrameLimit = 100;

    /// @brief 引っかかりと見なすのは、範囲の中央値のこの倍と kSpikeMinNs の両方を超えたフレーム
    inline constexpr double kSpikeRatio = 2.0;
    inline constexpr int64_t kSpikeMinNs = 33'300'000;

    /// @brief 数える範囲のフレームのまとめ（時間はナノ秒）
    struct FrameSummary
    {
        size_t counted = 0;
        double mean = 0.0;
        double median = 0.0;
        double p99 = 0.0;
        int64_t max = 0;
        size_t maxFrame = kNoFrame;
        uint64_t maxFrameNumber = 0; ///< いちばん長かったフレームの、画面に出す番号
        size_t waitFrames = 0;       ///< 待ちを数えられたフレームの数
        double workMedian = 0.0;     ///< 仕事（フレームの時間から待ちを引いた時間）の中央値
        double waitMedian = 0.0;     ///< 待ちの中央値
        double waitShare = 0.0;      ///< 待ちの合計 ÷ フレームの時間の合計
        bool hasGpu = false;
        double gpuPerFrame = 0.0;    ///< GPU のパス（いちばん外の区間）の合計の 1 フレームあたり
        double spikeThreshold = 0.0; ///< 引っかかりと見なす長さ
        size_t spikes = 0;
        int64_t spikeMax = 0;
    };

    /// @brief 重いフレーム 1 つ
    struct HeavyFrame
    {
        size_t frame = 0;
        uint64_t number = 0;    ///< 画面に出すフレームの番号
        int64_t time = 0;       ///< 記録の始まりからの時刻
        int64_t duration = 0;
        int64_t wait = -1;      ///< 待ち（数えられなければ -1）
        std::string zone;       ///< メインスレッドで自分だけの時間がいちばん長かった区間（待ちの区間は除く）
        int64_t zoneSelf = 0;
        std::string gpuPass;    ///< いちばん長かった GPU のパス（いちばん外の区間）
        int64_t gpuTime = 0;
        std::vector<std::string> events; ///< フレームの中の出来事（「群: 文」）

        int64_t Work() const { return wait < 0 ? duration : duration - wait; }
    };

    enum class DiagnosisLevel
    {
        Warning, ///< 数字の読み方が変わる（黄色）
        Note,    ///< 知っておくこと（薄い文字）
    };

    /// @brief 診断の帯の 1 項目
    struct Diagnosis
    {
        DiagnosisLevel level = DiagnosisLevel::Note;
        std::string text;   ///< 帯に出す文
        std::string detail; ///< 吹き出しに出す説明
    };

    /// @brief 数える範囲を数えた結果
    struct RangeAnalysis
    {
        FrameSummary summary;
        std::vector<HeavyFrame> heavy; ///< 長い順
    };

    /// @brief 範囲の中のフレームの待ちを数えてから、まとめと重いフレームを数える（鍵をかけた受け取り役から）
    void AnalyzeRange(const tracy::Worker& worker, FrameSnapshot& frames, SourceInfoCache& sources, const EventTrack& events,
        const FrameFilter& filter, size_t heavyLimit, RangeAnalysis& out);

    /// @brief 診断の帯の文（範囲で数える）
    std::vector<Diagnosis> Diagnose(const FrameSummary& summary, const FrameFilter& filter, const RecordInfo& info, const PlotSummary& plots);

    /// @brief [first, last) を範囲にして数えるフレームの決まりを作る
    FrameFilter BuildFilter(const FrameSnapshot& frames, const EventTrack& events, size_t first, size_t last, bool includeLoading,
        uint64_t version);

    /// @brief コマンドと比べる記録の範囲の決め方
    struct RangeSpec
    {
        bool afterLoading = false;   ///< 最初の読み込みが終わった次のフレームから
        double fromSeconds = -1.0;   ///< 記録の始まりからの秒（負なら決めない）
        double toSeconds = -1.0;
        bool includeLoading = false; ///< 読み込み中のフレームも数える
    };

    /// @brief 範囲の決め方から、数えるフレームの決まりを作る
    FrameFilter MakeFilter(const tracy::Worker& worker, const FrameSnapshot& frames, const EventTrack& events, const RangeSpec& spec);

    /// @brief 範囲の言葉に秒を添えないときの記録の始まり
    inline constexpr int64_t kNoOrigin = std::numeric_limits<int64_t>::min();

    /// @brief 数える範囲の言葉（フレーム a〜b の n フレーム（読み込み中の m フレームは外す）・x〜y 秒）
    /// @param origin 記録の始まりの時刻（受け取り役の GetFirstTime）。kNoOrigin なら秒を添えない
    std::string FilterRangeText(const FrameSnapshot& frames, const FrameFilter& filter, int64_t origin = kNoOrigin);

    /// @brief 開いた記録（ファイル）から、フレームと出来事と読み込み中の印を全部写す（鍵をかけた受け取り役から）
    void CopyWholeRecord(const tracy::Worker& worker, FrameSnapshot& frames, EventTrack& events, SourceInfoCache& sources);
}
