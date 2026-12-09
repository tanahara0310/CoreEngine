#include "pch.h"

#ifdef CORE_EDITOR

#include "RemoteControlSubsystem.h"

#include "EngineSystem/EngineSystem.h"
#include "EngineSystem/EngineVersion.h"
#include "EngineSystem/PlaybackState.h"
#include "Graphics/PostEffect/Effect/PostEffectManager.h"
#include "Graphics/RHI/Command/FrameSync.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Input/InputManager.h"
#include "Utility/CommandLine/CommandLine.h"
#include "Utility/CVar/CVarTemporaryValues.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"
#include "Utility/String/Utf8.h"
#include "WinApp/WinApp.h"

#include <charconv>
#include <format>
#include <fstream>

namespace CoreEngine::Editor
{
    namespace
    {
        using json = nlohmann::json;

        constexpr uint16_t kFirstPort = 27980;
        constexpr int kPortAttempts = 20;

        std::string Dump(const json& value)
        {
            return value.dump(-1, ' ', false, json::error_handler_t::replace);
        }

        std::optional<uint16_t> ParsePort(const std::wstring& text)
        {
            const std::string narrow = WideToUtf8(text);
            unsigned value = 0;
            const auto [end, error] = std::from_chars(narrow.data(), narrow.data() + narrow.size(), value);
            if (error != std::errc{} || end != narrow.data() + narrow.size() || value == 0 || value > 65535) {
                return std::nullopt;
            }
            return static_cast<uint16_t>(value);
        }

        std::string LocalTimeText(std::chrono::system_clock::time_point time)
        {
            const std::chrono::zoned_time local{
                std::chrono::current_zone(), std::chrono::time_point_cast<std::chrono::seconds>(time) };
            return std::format("{:%Y-%m-%dT%H:%M:%S}", local);
        }

        void Log(LogLevel level, const std::string& message)
        {
            Logger::GetInstance().Log("命令の口: " + message, level, LogCategory::System);
        }
    }

    void RemoteControlSubsystem::Initialize(EngineSystem* engine, const EngineConfig&)
    {
        engine_ = engine;
        if (CommandLine::HasOption(L"--no-remote")) {
            Log(LogLevel::Info, "--no-remote が付いているので開きません");
            return;
        }

        uint16_t firstPort = kFirstPort;
        int attempts = kPortAttempts;
        if (CommandLine::HasOption(L"--remote-port")) {
            const std::optional<uint16_t> port = ParsePort(CommandLine::GetValue(L"--remote-port"));
            if (!port) {
                Log(LogLevel::Warn, "--remote-port の番号が読めないので開きません（1〜65535）");
                return;
            }
            firstPort = *port;
            attempts = 1;
        }

        const json busy = {
            { "seq", 0 },
            { "type", "event" },
            { "event", "busy" },
            { "body", { { "message", "ほかの道具がつないでいます。つなげるのは同時に 1 本だけです" } } },
        };
        if (!server_.Start(firstPort, attempts, Dump(busy))) {
            Log(LogLevel::Warn, "開けませんでした。" + server_.GetLastError());
            return;
        }

        logs_.Start();
        if (InputManager* const inputManager = engine->GetService<InputManager>()) {
            input_.Initialize(&inputManager->GetQuery());
        }
        capture_.Initialize(engine->GetService<GraphicsCore>(), engine->GetService<PostEffectManager>());
        context_.engine = engine;
        context_.logs = &logs_;
        context_.input = &input_;
        context_.capture = &capture_;
        context_.ui = &ui_;
        context_.port = server_.GetPort();
        WriteConnectionFile();
        Log(LogLevel::Info, std::format("127.0.0.1:{} で受けています", server_.GetPort()));
    }

    void RemoteControlSubsystem::Finalize()
    {
        CVarTemporaryValues::RestoreAll();
        input_.ReleaseAll();
        ui_.Detach();
        capture_.Finalize();
        wait_.reset();
        pendingMessages_.clear();
        logs_.Unsubscribe();
        logs_.Stop();
        server_.Stop();
        RemoveConnectionFile();
        connection_ = 0;
        engine_ = nullptr;
    }

    void RemoteControlSubsystem::BeginFrame()
    {
        if (!server_.IsRunning()) {
            return;
        }

        input_.Advance();
        capture_.Complete();

        for (LocalServer::Inbound& inbound : server_.TakeInbound()) {
            switch (inbound.kind) {
            case LocalServer::Inbound::Kind::Connected:
                OnConnected(inbound.connection);
                break;
            case LocalServer::Inbound::Kind::Message:
                if (inbound.connection == connection_) {
                    pendingMessages_.push_back(std::move(inbound.text));
                }
                break;
            case LocalServer::Inbound::Kind::Disconnected:
                if (inbound.connection == connection_) {
                    OnDisconnected(inbound.text);
                }
                break;
            }
        }

        ResumeWait();
        while (!wait_ && !quitting_ && !pendingMessages_.empty()) {
            const std::string text = std::move(pendingMessages_.front());
            pendingMessages_.pop_front();
            HandleMessage(text);
        }

        SendSubscribedLogs();

        if (context_.quitRequested) {
            context_.quitRequested = false;
            quitting_ = true;
            if (WinApp* const app = engine_ ? engine_->GetWinApp() : nullptr) {
                app->RequestQuit();
            }
        }
    }

    void RemoteControlSubsystem::BeforePresent(const FrameContext& frame)
    {
        if (server_.IsRunning()) {
            capture_.Record(frame.cmdList);
        }
    }

    void RemoteControlSubsystem::AfterPresent()
    {
        if (server_.IsRunning()) {
            capture_.AfterPresent();
        }
    }

    void RemoteControlSubsystem::HandleMessage(const std::string& text)
    {
        const json request = json::parse(text, nullptr, false);
        if (request.is_discarded() || !request.is_object()) {
            SendResponse(0, {}, RemoteReply::Fail("JSON のオブジェクトとして読めません"));
            return;
        }

        int64_t requestSeq = 0;
        if (const auto it = request.find("seq"); it != request.end() && it->is_number_integer()) {
            requestSeq = it->get<int64_t>();
        }
        std::string command;
        if (const auto it = request.find("command"); it != request.end() && it->is_string()) {
            command = it->get<std::string>();
        }
        if (const auto it = request.find("type"); it != request.end() && *it != "request") {
            SendResponse(requestSeq, command, RemoteReply::Fail("type は request にしてください"));
            return;
        }
        if (command.empty()) {
            SendResponse(requestSeq, command, RemoteReply::Fail("command がありません（hello で一覧）"));
            return;
        }

        static const json kNoArguments = json::object();
        const json* arguments = &kNoArguments;
        if (const auto it = request.find("arguments"); it != request.end() && !it->is_null()) {
            if (!it->is_object()) {
                SendResponse(requestSeq, command, RemoteReply::Fail("arguments はオブジェクトで渡してください"));
                return;
            }
            arguments = &*it;
        }

        const RemoteCommand* const handler = FindRemoteCommand(command);
        if (!handler) {
            SendResponse(requestSeq, command,
                RemoteReply::Fail(std::format("知らない命令です: {}（hello で一覧）", command)));
            return;
        }

        context_.logMark = lastCommandStart_;
        lastCommandStart_ = logs_.NextIndex();

        std::optional<RemoteOutcome> outcome;
        try {
            outcome.emplace(handler->run(context_, *arguments));
        } catch (const std::exception& e) {
            SendResponse(requestSeq, command,
                RemoteReply::Fail(std::format("命令の途中で例外が出ました: {}", e.what())));
            return;
        }

        if (outcome->reply) {
            SendResponse(requestSeq, command, *outcome->reply);
            return;
        }

        PendingWait pending;
        pending.requestSeq = requestSeq;
        pending.command = command;
        pending.waiter = std::move(outcome->waiter);
        pending.onTimeout = std::move(outcome->onTimeout);
        pending.timeoutMessage = std::move(outcome->timeoutMessage);
        if (outcome->timeoutSec > 0.0) {
            pending.deadline = std::chrono::steady_clock::now()
                + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::duration<double>(outcome->timeoutSec));
        }
        wait_ = std::move(pending);
        ResumeWait();
    }

    void RemoteControlSubsystem::ResumeWait()
    {
        if (!wait_) {
            return;
        }

        std::optional<RemoteReply> reply;
        try {
            reply = wait_->waiter();
        } catch (const std::exception& e) {
            reply = RemoteReply::Fail(std::format("命令の途中で例外が出ました: {}", e.what()));
        }
        if (!reply && wait_->deadline && std::chrono::steady_clock::now() >= *wait_->deadline) {
            if (wait_->onTimeout) {
                wait_->onTimeout();
            }
            reply = RemoteReply::Fail(wait_->timeoutMessage);
        }
        if (!reply) {
            return;
        }

        const PendingWait finished = std::move(*wait_);
        wait_.reset();
        SendResponse(finished.requestSeq, finished.command, *reply);
    }

    void RemoteControlSubsystem::SendResponse(int64_t requestSeq, const std::string& command, const RemoteReply& reply)
    {
        json message = {
            { "seq", ++seq_ },
            { "type", "response" },
            { "request_seq", requestSeq },
            { "command", command },
            { "success", reply.success },
        };
        if (!reply.success) {
            message["message"] = reply.message;
        }
        message["body"] = reply.body;
        server_.Send(connection_, Dump(message));
    }

    void RemoteControlSubsystem::SendEvent(const char* event, json body)
    {
        const json message = {
            { "seq", ++seq_ },
            { "type", "event" },
            { "event", event },
            { "body", std::move(body) },
        };
        server_.Send(connection_, Dump(message));
    }

    void RemoteControlSubsystem::SendSubscribedLogs()
    {
        if (connection_ == 0 || !logs_.IsSubscribed()) {
            return;
        }
        const RemoteLogRelay::Taken taken = logs_.TakeSubscribed();
        if (taken.dropped > 0) {
            SendEvent("log", {
                { "level", "warn" },
                { "category", "RemoteControl" },
                { "text", std::format("ログが {} 行あふれて送れませんでした", taken.dropped) },
            });
        }
        for (const RemoteLogRelay::Line& line : taken.lines) {
            SendEvent("log", RemoteLogRelay::ToJson(line));
        }
    }

    void RemoteControlSubsystem::OnConnected(uint32_t connection)
    {
        if (connection_ != 0) {
            OnDisconnected("新しいつなぎに替わりました");
        }
        connection_ = connection;
        seq_ = 0;
        lastCommandStart_ = logs_.NextIndex();
        context_.logMark = lastCommandStart_;
        Log(LogLevel::Info, "道具がつなぎました");
    }

    void RemoteControlSubsystem::OnDisconnected(const std::string& reason)
    {
        wait_.reset();
        pendingMessages_.clear();
        logs_.Unsubscribe();
        capture_.CancelAll();
        const size_t released = input_.ReleaseAll();
        ui_.CancelAll();
        const size_t restored = CVarTemporaryValues::RestoreAll();

        PlaybackStateManager& playback = PlaybackStateManager::GetInstance();
        const bool wasInPlayMode = playback.IsInPlayMode();
        playback.Stop();

        connection_ = 0;
        Log(LogLevel::Info, std::format("つなぎが切れました（{}）。一時的に変えた CVar を {} 個戻し、押したことにした入力を {} 個離しました{}",
            reason, restored, released, wasInPlayMode ? "。再生を止めます" : ""));
    }

    void RemoteControlSubsystem::WriteConnectionFile()
    {
        connectionFile_ = ProjectPaths::Intermediate("RemoteControl.json");
        std::error_code error;
        std::filesystem::create_directories(connectionFile_.parent_path(), error);

        const json info = {
            { "port", server_.GetPort() },
            { "pid", static_cast<uint32_t>(GetCurrentProcessId()) },
            { "version", kEngineVersion },
            { "project", WideToUtf8(ProjectPaths::ProjectRoot().wstring()) },
            { "startedAt", LocalTimeText(std::chrono::system_clock::now()) },
        };
        std::ofstream out(connectionFile_, std::ios::binary | std::ios::trunc);
        if (!out) {
            Log(LogLevel::Warn, "接続先のファイルを書けませんでした: " + WideToUtf8(connectionFile_.wstring()));
            connectionFile_.clear();
            return;
        }
        out << info.dump(2, ' ', false, json::error_handler_t::replace) << '\n';
    }

    void RemoteControlSubsystem::RemoveConnectionFile()
    {
        if (connectionFile_.empty()) {
            return;
        }
        json info;
        {
            std::ifstream in(connectionFile_, std::ios::binary);
            info = json::parse(in, nullptr, false);
        }
        // 同じプロジェクトを後から開いた別のエディタが書き直していたら残す
        const auto pid = info.is_object() ? info.find("pid") : info.end();
        if (pid != info.end() && pid->is_number_unsigned()
            && pid->get<uint32_t>() == static_cast<uint32_t>(GetCurrentProcessId())) {
            std::error_code error;
            std::filesystem::remove(connectionFile_, error);
        }
        connectionFile_.clear();
    }
}

#endif // CORE_EDITOR
