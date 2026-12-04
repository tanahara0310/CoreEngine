#pragma once

#include "Capture/FrameSnapshot.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

/// @file FrameFilter.h
/// @brief 数えるフレーム（選んだ範囲の中で、読み込み中を外したフレーム）と、時刻からフレームを引く道具・中央値と p99 の数え方

namespace CoreEngine::Profiler
{
    /// @brief どのフレームにも入らない
    inline constexpr size_t kNoFrame = static_cast<size_t>(-1);

    /// @brief 数えるフレームの決まり。中身は鍵の外でも読める（受け取り役の物を指さない）
    struct FrameFilter
    {
        size_t first = 0;           ///< 範囲の最初のフレーム
        size_t last = 0;            ///< 範囲の終わり（このフレームは入らない）
        size_t counted = 0;         ///< 範囲の中で数えるフレームの数
        size_t loadingInRange = 0;  ///< 範囲の中の読み込み中のフレームの数
        bool includeLoading = false;
        const std::vector<uint8_t>* loading = nullptr; ///< フレームごとの読み込み中の印（EventTrack が持つ）
        uint64_t version = 0;       ///< 範囲・読み込み中の扱い・読み込み中の印が変わると変わる（範囲の終わりが最新へ伸びるだけでは変わらない）

        bool InRange(size_t frame) const { return frame >= first && frame < last; }
        bool IsLoading(size_t frame) const { return loading && frame < loading->size() && (*loading)[frame] != 0; }
        bool Counts(size_t frame) const { return InRange(frame) && (includeLoading || !IsLoading(frame)); }
    };

    /// @brief 終わったフレームの数（受け取りの最中の最後のフレームは入れない）
    inline size_t CompleteFrameCount(const FrameSnapshot& frames)
    {
        const size_t count = frames.Count();
        return (count > 0 && !frames.IsComplete(count - 1)) ? count - 1 : count;
    }

    /// @brief time を含むフレーム（どのフレームにも入らなければ kNoFrame）
    inline size_t FrameContaining(const FrameSnapshot& frames, int64_t time)
    {
        if (frames.Count() == 0 || time < frames.At(0).begin) {
            return kNoFrame;
        }
        const size_t index = frames.FindFrame(time);
        const FrameTime& frame = frames.At(index);
        return (time >= frame.begin && time < frame.end) ? index : kNoFrame;
    }

    /// @brief 小さい順に並べた値の q（0〜1）の位置の値。位置が値の間に来たら、両隣を線でつないだ値にする
    /// @param zeros sorted の前に並ぶ 0 の数（その区間が出なかったフレーム）
    inline double Percentile(const std::vector<int64_t>& sorted, size_t zeros, double q)
    {
        const size_t count = sorted.size() + zeros;
        if (count == 0) {
            return 0.0;
        }
        const auto at = [&](size_t index) {
            return index < zeros ? 0.0 : static_cast<double>(sorted[index - zeros]);
        };
        const double position = std::clamp(q, 0.0, 1.0) * static_cast<double>(count - 1);
        const size_t low = static_cast<size_t>(std::floor(position));
        const size_t high = std::min(low + 1, count - 1);
        const double t = position - static_cast<double>(low);
        return at(low) + (at(high) - at(low)) * t;
    }
}
