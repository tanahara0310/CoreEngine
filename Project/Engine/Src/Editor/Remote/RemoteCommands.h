#pragma once

#include "externals/nlohmann/single_include/nlohmann/json.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

/// @file
/// @brief 命令の口で受ける命令の表

namespace CoreEngine
{
    class EngineSystem;
    enum class LogLevel;
}

namespace CoreEngine::Editor
{
    class RemoteEditorUi;
    class RemoteFrameCapture;
    class RemoteInput;
    class RemoteLogRelay;

    /// @brief 命令への返事
    struct RemoteReply
    {
        bool success = true;
        std::string message;  ///< 断ったときの理由
        nlohmann::json body = nlohmann::json::object();

        static RemoteReply Ok(nlohmann::json body = nlohmann::json::object());
        static RemoteReply Fail(std::string message);
    };

    /// @brief 待つ命令の続き（毎フレーム呼ばれ、返事が決まったら値を返す）
    using RemoteWaiter = std::function<std::optional<RemoteReply>()>;

    /// @brief 命令を実行した結果（すぐ返すか、条件がそろうまで待つか）
    struct RemoteOutcome
    {
        std::optional<RemoteReply> reply;
        RemoteWaiter waiter;
        double timeoutSec = 0.0;            ///< 0 以下なら時間切れにしない
        std::string timeoutMessage;
        std::function<void()> onTimeout;    ///< 時間切れのときに頼みを取り消す処理

        RemoteOutcome(RemoteReply immediate) : reply(std::move(immediate)) {}

        /// @brief 条件がそろうまで返事を待つ
        static RemoteOutcome Wait(RemoteWaiter waiter, double timeoutSec, std::string timeoutMessage,
                                  std::function<void()> onTimeout = {});

    private:
        RemoteOutcome() = default;
    };

    /// @brief 命令が使うもの
    struct RemoteCommandContext
    {
        EngineSystem* engine = nullptr;
        RemoteLogRelay* logs = nullptr;
        RemoteInput* input = nullptr;
        RemoteFrameCapture* capture = nullptr;
        RemoteEditorUi* ui = nullptr;
        uint16_t port = 0;
        uint64_t logMark = 0;        ///< 一つ前の命令を始めたときのログの番号（wait.log はここから探す）
        bool quitRequested = false;  ///< 返事を送った後にエディタを閉じる
    };

    /// @brief 命令 1 つ
    struct RemoteCommand
    {
        std::string_view name;
        std::string_view summary;  ///< hello の一覧に出す説明
        RemoteOutcome (*run)(RemoteCommandContext& context, const nlohmann::json& arguments);
    };

    /// @brief 命令の一覧
    std::span<const RemoteCommand> GetRemoteCommands();

    /// @brief 名前で命令を探す
    /// @return 無ければ nullptr
    const RemoteCommand* FindRemoteCommand(std::string_view name);

    /// @brief 再生の状態の名前（"editing" / "playing" / "paused"）
    const char* PlaybackStateName();

    /// @brief ログの段の名前（"trace" 〜 "critical"）
    const char* LogLevelName(LogLevel level);
}
