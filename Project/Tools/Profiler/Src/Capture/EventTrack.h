#pragma once

#include "Capture/FrameFilter.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace tracy
{
    class Worker;
    struct MessageData;
}

/// @file EventTrack.h
/// @brief エンジンが送った出来事（「群: 文」のメッセージ）を写し、読み込み中のフレームを決める

namespace CoreEngine::Profiler
{
    class SourceInfoCache;

    /// @brief 出来事 1 つ（時刻はナノ秒）
    struct ProfileEvent
    {
        int64_t time = 0;
        size_t frame = kNoFrame; ///< 出来事が入るフレーム（記録のフレームの外なら kNoFrame）
        std::string group;       ///< 「群: 文」の群
        std::string text;        ///< 「群: 文」の文
    };

    class EventTrack
    {
    public:
        /// @brief 写した中身を捨てる（記録を差し替えたとき）
        void Reset();

        /// @brief 鍵をかけた受け取り役から、増えた出来事を写し、出来事のフレームと読み込み中のフレームを決め直す
        void Update(const tracy::Worker& worker, const FrameSnapshot& frames, SourceInfoCache& sources);

        /// @brief 時刻の順の出来事
        const std::vector<ProfileEvent>& Events() const { return events_; }

        /// @brief time が [begin, end) に入る出来事の番号の範囲
        std::pair<size_t, size_t> Between(int64_t begin, int64_t end) const;

        /// @brief フレームごとの読み込み中の印（終わったフレームの数だけ並ぶ）
        const std::vector<uint8_t>& Loading() const { return loading_; }
        bool IsLoading(size_t frame) const { return frame < loading_.size() && loading_[frame] != 0; }

        /// @brief 読み込み中を出来事で決めたか（出来事の無い古い記録は、読み込みの種類の区間で決める）
        bool LoadingFromEvents() const { return hasEvents_; }

        /// @brief 最初の読み込みが終わった次のフレーム（読み込みが無ければ 0）
        size_t FirstAfterLoading() const { return firstAfterLoading_; }

        /// @brief 読み込み中の印が、前に決めたフレームの所で変わると増える
        uint64_t Version() const { return version_; }

        /// @brief 終わったフレームの全部について、読み込み中の印を決め終えたか（読み込みの種類の区間は 1 回に 2000 フレームずつ探す）
        bool Settled(const FrameSnapshot& frames) const { return hasEvents_ || checkedZones_ >= CompleteFrameCount(frames); }

        /// @brief エンジンの出来事のメッセージか（重さ Info・出来事の色）
        static bool IsEventMessage(const tracy::MessageData& message);

    private:
        void CopyEvents(const tracy::Worker& worker);
        void CheckLoadZones(const tracy::Worker& worker, const FrameSnapshot& frames, SourceInfoCache& sources, size_t complete);
        void RebuildLoading(const FrameSnapshot& frames, size_t complete);
        static void Mark(std::vector<uint8_t>& loading, size_t from, size_t to);

        std::vector<ProfileEvent> events_;
        size_t seenMessages_ = 0;                        ///< 出来事かどうかを見たメッセージの数
        const tracy::MessageData* lastSeen_ = nullptr;   ///< 最後に見たメッセージ（途中へ差し込まれたら全部見直す）
        bool hasEvents_ = false;
        bool eventsChanged_ = false;

        std::vector<uint8_t> loadZone_; ///< 出来事の無い記録で、メインスレッドに読み込みの種類の区間があったフレーム
        std::vector<uint8_t> loading_;
        size_t firstAfterLoading_ = 0;
        uint64_t version_ = 0;
        size_t lastFrameCount_ = 0;
        size_t checkedZones_ = 0;  ///< 読み込みの種類の区間を探し終えたフレームの数
    };
}
