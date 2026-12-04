#pragma once

/// @file ProfileEvents.h
/// @brief 出来事と警告・エラーを直近の数秒だけ手元に持つ控え（エディタのあるビルドだけ）
/// @details CORE_PROFILE_EVENT はここへ控えてから Tracy へ送る。引っかかりの自動記録が、
///          跳ねたフレームの前後の出来事とログを読む。

#ifdef CORE_EDITOR

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace CoreEngine::ProfileEvents
{
    /// @brief 控えの種類
    enum class Kind : uint8_t
    {
        Event,   ///< CORE_PROFILE_EVENT の出来事（「群: 文」）
        Warning, ///< ログの警告
        Error,   ///< ログのエラー
    };

    /// @brief 控えた 1 件
    struct Entry
    {
        std::chrono::system_clock::time_point time{};
        Kind kind = Kind::Event;
        std::string text;
    };

    /// @brief 出来事を「group: text」で控え、Tracy がつないでいれば送る
    void Record(std::string_view group, std::string_view text);

    /// @brief ログの警告・エラーを控える（time はログを書いた時刻）
    void RecordLog(Kind kind, std::chrono::system_clock::time_point time, std::string_view text);

    /// @brief from から to までの控えを時刻の順に返す
    std::vector<Entry> Between(std::chrono::system_clock::time_point from, std::chrono::system_clock::time_point to);

    /// @brief このフレームと次のフレームを、引っかかりとして数えないフレームにする
    void MarkUnsteadyFrame();

    /// @brief フレームの終わりに 1 回呼び、このフレームが数えないフレームかを返す
    bool ConsumeUnsteadyFrame();
}

#endif // CORE_EDITOR
