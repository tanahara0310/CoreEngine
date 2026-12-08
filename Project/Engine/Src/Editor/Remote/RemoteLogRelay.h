#pragma once

#include "Utility/Logger/Logger.h"
#include "externals/nlohmann/single_include/nlohmann/json.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// @file
/// @brief 命令の口へ渡すため、ログの直近の行を溜める

namespace CoreEngine::Editor
{
    /// @brief ログの直近の行を溜め、探したり、購読に合う行を取り出したりする
    /// @details 行はログのワーカースレッドから積まれる。それ以外の関数はメインスレッドから呼ぶ。
    class RemoteLogRelay
    {
    public:
        /// @brief 溜めた 1 行
        struct Line
        {
            uint64_t index = 0;  ///< 起動してからの通し番号
            std::chrono::system_clock::time_point time;
            LogLevel level = LogLevel::Info;
            std::string category;
            std::string text;
        };

        /// @brief 購読の取り出しの結果
        struct Taken
        {
            std::vector<Line> lines;
            uint64_t dropped = 0;  ///< 溜められる数を超えて渡せなかった行の数
        };

        RemoteLogRelay() = default;
        ~RemoteLogRelay();

        RemoteLogRelay(const RemoteLogRelay&) = delete;
        RemoteLogRelay& operator=(const RemoteLogRelay&) = delete;

        /// @brief ログを受け取り始める
        void Start();

        /// @brief ログを受け取るのをやめる
        void Stop();

        /// @brief 次に積まれる行の番号
        uint64_t NextIndex() const;

        /// @brief after 以降で条件に合う最初の行を探す
        /// @param contains 本文に含む文字（空なら問わない）
        /// @param category カテゴリ（空なら問わない。"Graphics" は "Graphics/Heap" にも合う）
        std::optional<Line> FindSince(uint64_t after, std::string_view contains, std::string_view category) const;

        /// @brief 購読を始める（この後に積まれた行から渡す）
        /// @param minLevel これより低い段の行は渡さない
        /// @param categories 渡すカテゴリ（空なら全部）
        void Subscribe(LogLevel minLevel, std::vector<std::string> categories);

        /// @brief 購読をやめる
        void Unsubscribe();

        bool IsSubscribed() const noexcept { return subscribed_; }

        /// @brief 購読に合う、まだ渡していない行を取り出す
        Taken TakeSubscribed();

        /// @brief カテゴリが条件に合うか（"Graphics" は "Graphics/Heap" にも合う）
        static bool MatchesCategory(std::string_view lineCategory, std::string_view wanted);

        /// @brief 1 行を {index, time, level, category, text} にする（time はこの PC の時刻 "HH:MM:SS.mmm"）
        static nlohmann::json ToJson(const Line& line);

    private:
        void Push(const Logger::Record& record);

        static constexpr size_t kCapacity = 4096;

        int listenerId_ = 0;

        // 積む段の下限（購読で下げる）
        std::atomic<int> captureLevel_ = static_cast<int>(LogLevel::Info);

        mutable std::mutex mutex_;
        std::deque<Line> lines_;
        uint64_t nextIndex_ = 0;

        bool subscribed_ = false;
        LogLevel subscribeLevel_ = LogLevel::Info;
        std::vector<std::string> subscribeCategories_;
        uint64_t subscribeNext_ = 0;
    };
}
