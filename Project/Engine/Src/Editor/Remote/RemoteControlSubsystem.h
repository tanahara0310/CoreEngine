#pragma once

#ifdef CORE_EDITOR

#include "EngineSystem/Subsystem/IEngineSubsystem.h"
#include "LocalServer.h"
#include "RemoteCommands.h"
#include "RemoteEditorUi.h"
#include "RemoteFrameCapture.h"
#include "RemoteInput.h"
#include "RemoteLogRelay.h"

#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <optional>
#include <string>

/// @file
/// @brief 動いているエディタを同じ PC の中から命令で動かす口

namespace CoreEngine::Editor
{
    /// @brief 命令の口（127.0.0.1 で受け、届いた命令をメインスレッドで 1 つずつ実行する）
    /// @details 起動の引数 --no-remote で開かない。--remote-port N で番号を決め打ちする。
    ///          受けている番号は <プロジェクト>/Intermediate/RemoteControl.json に書く。
    ///          つなぎが切れたら、一時的に変えた CVar を戻し、押したことにした入力（エディタの画面へのものも）を離し、
    ///          再生を止め、ログの購読と撮る頼みをやめる。
    class RemoteControlSubsystem : public IEngineSubsystem
    {
    public:
        RemoteControlSubsystem() = default;
        ~RemoteControlSubsystem() override = default;

        RemoteControlSubsystem(const RemoteControlSubsystem&) = delete;
        RemoteControlSubsystem& operator=(const RemoteControlSubsystem&) = delete;

        const char* GetName() const noexcept override { return "RemoteControlSubsystem"; }

        void Initialize(EngineSystem* engine, const EngineConfig& config) override;
        void Finalize() override;

        /// @brief 届いた命令を実行し、待っている命令を進め、購読しているログを送る
        void BeginFrame() override;

        /// @brief 撮る頼みがあれば、描き終えた絵を読み戻し用のバッファへ写す
        void BeforePresent(const FrameContext& frame) override;

        /// @brief 写しを積んだフレームを控える
        void AfterPresent() override;

        /// @brief 受けている番号（受けていなければ 0）
        uint16_t GetPort() const noexcept { return server_.IsRunning() ? server_.GetPort() : 0; }

        /// @brief 道具がつないでいるか
        bool IsConnected() const noexcept { return connection_ != 0; }

    private:
        /// @brief 返事を待っている命令
        struct PendingWait
        {
            int64_t requestSeq = 0;
            std::string command;
            RemoteWaiter waiter;
            std::function<void()> onTimeout;
            std::string timeoutMessage;
            std::optional<std::chrono::steady_clock::time_point> deadline;
        };

        void HandleMessage(const std::string& text);

        /// @brief 待っている命令の条件を見て、そろったか時間切れなら返事を送る
        void ResumeWait();

        void SendResponse(int64_t requestSeq, const std::string& command, const RemoteReply& reply);
        void SendEvent(const char* event, nlohmann::json body);
        void SendSubscribedLogs();

        void OnConnected(uint32_t connection);
        void OnDisconnected(const std::string& reason);

        void WriteConnectionFile();
        void RemoveConnectionFile();

        EngineSystem* engine_ = nullptr;
        LocalServer server_;
        RemoteLogRelay logs_;
        RemoteInput input_;
        RemoteFrameCapture capture_;
        RemoteEditorUi ui_;
        RemoteCommandContext context_;

        uint32_t connection_ = 0;
        int64_t seq_ = 0;
        std::deque<std::string> pendingMessages_;
        std::optional<PendingWait> wait_;
        uint64_t lastCommandStart_ = 0;
        bool quitting_ = false;
        std::filesystem::path connectionFile_;
    };
}

#endif // CORE_EDITOR
