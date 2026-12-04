#pragma once

/// @file ProfileZone.h
/// @brief Tracy による区間の計測
/// @details エディタのあるビルド（Debug・Development）だけで Tracy を使い、Release では全部何もしない。
///          Tracy のヘッダは必ずこのファイルから読む（Tracy の設定をここだけで決め、
///          Tracy の本体の TracyClientUnit.cpp も同じ設定でコンパイルする）。
///          設定は次の 2 つ。
///          - TRACY_ON_DEMAND … Tracy の画面がつないでいる間だけ記録する（つないでいなければほぼ止まっている）
///          - TRACY_ONLY_LOCALHOST … 同じマシンからだけつなげる
///          CORE_NO_TRACY を定義すると、エディタのあるビルドでも Tracy を外す。

#if defined(CORE_EDITOR) && !defined(CORE_NO_TRACY)
#define CORE_TRACY_ENABLED 1
#else
#define CORE_TRACY_ENABLED 0
#endif

#if CORE_TRACY_ENABLED

#ifndef TRACY_ENABLE
#define TRACY_ENABLE
#endif
#ifndef TRACY_ON_DEMAND
#define TRACY_ON_DEMAND
#endif
#ifndef TRACY_ONLY_LOCALHOST
#define TRACY_ONLY_LOCALHOST
#endif

#pragma warning(push)
#pragma warning(disable : 4018 4100 4127 4189 4244 4245 4267 4324 4456 4457 4458 4459 4505 4702 4706 4996)
#include "Externals/tracy/public/tracy/Tracy.hpp"
#pragma warning(pop)

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace CoreEngine::ProfileDetail
{
    /// @brief 出来事のメッセージの色（0xRRGGBB）
    inline constexpr uint32_t kEventColor = 0x58A6FF;

    /// @brief 区間の文へ「label=value」の 1 行を足す（記録していない区間では何もしない）
    inline void AddZoneLine(tracy::ScopedZone& zone, const char* label, std::string_view value)
    {
        if (!zone.IsActive()) {
            return;
        }
        std::string line(label);
        line += '=';
        line.append(value.data(), value.size());
        zone.Text(line.data(), line.size());
    }

    /// @brief 区間の文へ「label=数」の 1 行を足す
    inline void AddZoneCount(tracy::ScopedZone& zone, const char* label, uint64_t value)
    {
        if (!zone.IsActive()) {
            return;
        }
        char digits[24];
        const int length = std::snprintf(digits, sizeof(digits), "%llu", static_cast<unsigned long long>(value));
        AddZoneLine(zone, label, std::string_view(digits, static_cast<size_t>((std::max)(length, 0))));
    }

    /// @brief 「group: text」を重さ Info・出来事の色のメッセージとして送る
    inline void SendEvent(std::string_view group, std::string_view text)
    {
        std::string message(group);
        message += ": ";
        message.append(text.data(), text.size());
        TracyMessageC(message.data(), message.size(), kEventColor);
    }
}

#define CORE_PROFILE_CONCAT_INNER(a, b) a##b
#define CORE_PROFILE_CONCAT(a, b) CORE_PROFILE_CONCAT_INNER(a, b)

/// @brief この行からスコープの終わりまでを 1 区間として記録する（名前は文字列リテラル）
#define CORE_PROFILE_ZONE(name) ZoneScopedN(name)

/// @brief CORE_PROFILE_ZONE の、名前が実行時に決まる版（const char*。区間の間だけ生きていればよい）
#define CORE_PROFILE_ZONE_TRANSIENT(name) \
    ZoneTransientN(CORE_PROFILE_CONCAT(coreProfileZone_, __LINE__), (name), true)

/// @brief CORE_PROFILE_ZONE の、区間を変数 var で指せる版（CORE_PROFILE_ZONE_COUNT・CORE_PROFILE_ZONE_TEXT で使う）
#define CORE_PROFILE_ZONE_NAMED(var, name) ZoneNamedN(var, name, true)

/// @brief CORE_PROFILE_ZONE_TRANSIENT の、区間を変数 var で指せる版
#define CORE_PROFILE_ZONE_TRANSIENT_NAMED(var, name) ZoneTransientN(var, (name), true)

/// @brief 区間 var の文へ「label=数」の 1 行を足す（記録している間だけ。label は文字列リテラル）
#define CORE_PROFILE_ZONE_COUNT(var, label, value) \
    ::CoreEngine::ProfileDetail::AddZoneCount((var), (label), static_cast<uint64_t>(value))

/// @brief 区間 var の文へ「label=文字列」の 1 行を足す（記録している間だけ）
#define CORE_PROFILE_ZONE_TEXT(var, label, text) \
    ::CoreEngine::ProfileDetail::AddZoneLine((var), (label), (text))

/// @brief 記録の情報（版・構成など）を残す。つなぎ直しても毎回届く
#define CORE_PROFILE_APP_INFO(text) \
    do {                                                                  \
        const std::string_view coreProfileAppInfo_(text);                 \
        TracyAppInfo(coreProfileAppInfo_.data(), coreProfileAppInfo_.size()); \
    } while (0)

/// @brief 1 フレームの区切り（Present の後で 1 回）
#define CORE_PROFILE_FRAME() FrameMark

/// @brief Tracy の時間軸へ文字列を残す（text は size バイト）
#define CORE_PROFILE_MESSAGE(text, size) TracyMessage((text), (size))

/// @brief Tracy の時間軸へ重さつきの文字列を残す（severity は tracy::MessageSeverity の名前: Warning・Error など。text は size バイト）
#define CORE_PROFILE_LOG(severity, text, size) TracyLogString(tracy::MessageSeverity::severity, 0, 0, (size), (text))

/// @brief Tracy のグラフへ値を 1 つ送る（name は文字列リテラル。value は整数か浮動小数点数）
#define CORE_PROFILE_PLOT(name, value) TracyPlot(name, value)

/// @brief Tracy の画面がつないでいるか
#define CORE_PROFILE_IS_CONNECTED() (TracyIsConnected)

#else

#define CORE_PROFILE_ZONE(name) ((void)0)
#define CORE_PROFILE_ZONE_TRANSIENT(name) ((void)0)
#define CORE_PROFILE_ZONE_NAMED(var, name) ((void)0)
#define CORE_PROFILE_ZONE_TRANSIENT_NAMED(var, name) ((void)0)
#define CORE_PROFILE_ZONE_COUNT(var, label, value) ((void)sizeof(value))
#define CORE_PROFILE_ZONE_TEXT(var, label, text) ((void)sizeof(text))
#define CORE_PROFILE_APP_INFO(text) ((void)sizeof(text))
#define CORE_PROFILE_FRAME() ((void)0)
#define CORE_PROFILE_MESSAGE(text, size) ((void)0)
#define CORE_PROFILE_LOG(severity, text, size) ((void)0)
#define CORE_PROFILE_PLOT(name, value) ((void)0)
#define CORE_PROFILE_IS_CONNECTED() (false)

#endif

#ifdef CORE_EDITOR

#include "Utility/Profiler/ProfileEvents.h"

/// @brief 出来事を「group: text」で手元の控えへ残し、Tracy がつないでいれば時間軸へも送る
/// @details 控えは引っかかりの自動記録が読む。状態が変わるときだけ呼び、毎フレームは呼ばない。
#define CORE_PROFILE_EVENT(group, text) ::CoreEngine::ProfileEvents::Record((group), (text))

/// @brief このフレームと次のフレームを、引っかかりとして数えないフレームにする（読み込み・作り直しなど）
#define CORE_PROFILE_UNSTEADY_FRAME() ::CoreEngine::ProfileEvents::MarkUnsteadyFrame()

#else

#define CORE_PROFILE_EVENT(group, text) ((void)sizeof(text))
#define CORE_PROFILE_UNSTEADY_FRAME() ((void)0)

#endif
