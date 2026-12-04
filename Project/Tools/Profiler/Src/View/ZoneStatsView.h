#pragma once

#include "App/ViewState.h"
#include "Capture/FrameFilter.h"
#include "Capture/ZoneKind.h"

#include <cstdint>
#include <string>
#include <vector>

namespace tracy
{
    class Worker;
}

/// @file ZoneStatsView.h
/// @brief 区間の統計の表（数える範囲の中の、区間の種類ごとの回数・合計・1 フレームあたりの平均と中央値と p99・出たフレームの割合）と、選んだ行の推移と分布

namespace CoreEngine::Profiler
{
    class EventTrack;
    class FrameSnapshot;

    /// @brief 表の 1 行（区間の種類 1 つ分。数える範囲の中だけを数える）
    struct ZoneStatRow
    {
        int16_t srcloc = 0;      ///< 区間の場所の番号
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

    class ZoneStatsView
    {
    public:
        /// @brief 写した中身を捨てる（記録を差し替えたとき）
        void Reset();

        /// @brief 鍵をかけた受け取り役から、数える範囲の区間を数え直す（範囲を変えたときと、受け取りの最中は一定の間隔で）
        /// @param now 秒の時計（ImGui::GetTime）
        void Update(const tracy::Worker& worker, const FrameSnapshot& frames, const FrameFilter& filter, bool live, double now);

        /// @brief 鍵をかけた受け取り役から、選んだ行の推移と分布を数える
        void UpdateSelection(const tracy::Worker& worker, const FrameSnapshot& frames, const FrameFilter& filter, const ViewState& view,
            bool live, double now);

        /// @brief 表と、選んだ行の推移と分布を描く。「最大のフレームを開く」とグラフのクリックは view へ書く
        void Draw(const FrameSnapshot& frames, const EventTrack& events, ViewState& view);

        /// @brief 名前で絞り込み、種類の絞り込みを外す（gpu なら GPU の表にする）
        void ShowName(const std::string& name, bool gpu);

    private:
        /// @brief 時間の分布（時間はナノ秒。横は対数）
        struct Histogram
        {
            uint64_t count = 0;
            int64_t min = 0;
            int64_t max = 0;
            double median = 0.0;
            uint64_t overTarget = 0;   ///< 目標を超えた数
            int firstDecade = 0;       ///< 横の左端（ナノ秒の 10 の累乗の指数）
            int decades = 1;
            std::vector<uint32_t> bins;
        };

        /// @brief 選んだ行の推移と分布
        struct Distribution
        {
            bool valid = false;
            bool gpu = false;
            int16_t srcloc = 0;
            std::string name;
            std::string description;
            std::string location;
            int64_t target = 0;        ///< 数えたときの目標
            Histogram calls;           ///< 1 回ごとの時間
            Histogram frames;          ///< 出てきたフレームごとの合計
            uint64_t countedFrames = 0;
            double perFrameMean = 0.0;
            double perFrameP99 = 0.0;
            ZoneRef maxRef;            ///< いちばん長かった 1 回
            size_t maxFrame = 0;
            ZoneRef heaviestRef;       ///< 合計がいちばん長かったフレームの、いちばん長い 1 回
            size_t heaviestFrame = 0;
            size_t trendFirst = 0;     ///< 推移の最初のフレーム
            std::vector<double> trendX; ///< 推移の横（画面に出すフレームの番号）
            std::vector<double> trendY; ///< 推移の縦（フレームごとの合計のミリ秒。数えないフレームは NaN）
        };

        /// @brief 数えたときの範囲（変わったら数え直す）
        struct CountedRange
        {
            bool valid = false;
            uint64_t version = 0;
            size_t first = 0;
            size_t last = 0;
        };

        void CountRows(const tracy::Worker& worker, const FrameSnapshot& frames, const FrameFilter& filter, bool countCpu, bool countGpu);
        void SortRows(std::vector<ZoneStatRow>& rows) const;
        void RebuildVisible();
        void DrawToolbar();
        void DrawTable(float panelHeight);
        void DrawDistribution(const FrameSnapshot& frames, const EventTrack& events, ViewState& view);
        void DrawTrend(const FrameSnapshot& frames, const EventTrack& events, ViewState& view);
        void DrawHistogram(const Histogram& histogram, const char* caption);

        std::vector<ZoneStatRow> cpuRows_;
        std::vector<ZoneStatRow> gpuRows_;
        std::vector<const ZoneStatRow*> visible_; ///< 絞り込みの後の行（並べた順）

        bool cpuCounted_ = false;
        bool gpuCounted_ = false;
        bool waitingForStatistics_ = false;
        double lastCountTime_ = -1.0;
        CountedRange counted_;
        uint64_t countedFrames_ = 0;
        std::string rangeText_;   ///< 数えた範囲の言葉

        bool showGpu_ = false;
        int kindFilter_ = -1;      ///< -1 = すべて。それ以外は ZoneKind の番号
        char nameFilter_[128] = {};
        bool needsSort_ = true;
        bool needsVisible_ = true;
        int sortColumn_ = 3;       ///< 並べている列（既定は合計）
        bool sortAscending_ = false;

        bool hasSelection_ = false;
        bool selectionGpu_ = false;
        int16_t selectionSrcloc_ = 0;
        bool perFrameDistribution_ = false; ///< 分布を 1 フレームごとの合計で出す
        Distribution distribution_;
        CountedRange distributionRange_;
        double lastDistribution_ = -1.0;
        float infoHeight_ = 0.0f; ///< 分布の欄の左側の中身の高さ（前のフレームで測った値）
    };
}
