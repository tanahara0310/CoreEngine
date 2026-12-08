#include "pch.h"
#include "LocalServer.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <format>
#include <optional>

#pragma comment(lib, "ws2_32.lib")

namespace CoreEngine::Editor
{
    namespace
    {
        constexpr uintptr_t kNoSocket = static_cast<uintptr_t>(INVALID_SOCKET);
        constexpr size_t kMaxHeaderBytes = 8 * 1024;
        constexpr size_t kMaxBodyBytes = 16 * 1024 * 1024;
        constexpr size_t kMaxOutgoingBytes = 64 * 1024 * 1024;
        constexpr size_t kReceiveChunkBytes = 64 * 1024;
        constexpr int kSendChunkBytes = 1024 * 1024;
        constexpr std::chrono::milliseconds kStopFlushTime{ 500 };
        constexpr DWORD kBusySendTimeoutMs = 1000;

        SOCKET AsSocket(uintptr_t value)
        {
            return static_cast<SOCKET>(value);
        }

        std::string_view Trim(std::string_view text)
        {
            while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
                text.remove_prefix(1);
            }
            while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
                text.remove_suffix(1);
            }
            return text;
        }

        bool EqualsIgnoreCase(std::string_view a, std::string_view b)
        {
            return a.size() == b.size()
                && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
                    return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
                });
        }

        /// @brief 見出しから Content-Length の値を読む
        std::optional<size_t> ParseContentLength(std::string_view header)
        {
            while (!header.empty()) {
                const size_t lineEnd = header.find("\r\n");
                const std::string_view line = header.substr(0, lineEnd);
                header = (lineEnd == std::string_view::npos) ? std::string_view{} : header.substr(lineEnd + 2);

                const size_t colon = line.find(':');
                if (colon == std::string_view::npos || !EqualsIgnoreCase(Trim(line.substr(0, colon)), "Content-Length")) {
                    continue;
                }
                const std::string_view value = Trim(line.substr(colon + 1));
                size_t length = 0;
                const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), length);
                if (error != std::errc{} || end != value.data() + value.size()) {
                    return std::nullopt;
                }
                return length;
            }
            return std::nullopt;
        }
    }

    LocalServer::~LocalServer()
    {
        Stop();
    }

    bool LocalServer::Start(uint16_t firstPort, int attempts, std::string busyBody)
    {
        if (IsRunning()) {
            return true;
        }
        lastError_.clear();
        busyBody_ = std::move(busyBody);

        WSADATA data{};
        if (const int result = WSAStartup(MAKEWORD(2, 2), &data); result != 0) {
            lastError_ = std::format("Winsock を始められませんでした（{}）", result);
            return false;
        }
        wsaStarted_ = true;

        SOCKET listener = INVALID_SOCKET;
        int lastCode = 0;
        for (int i = 0; i < attempts; ++i) {
            const int candidate = static_cast<int>(firstPort) + i;
            if (candidate > 65535) {
                break;
            }
            const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (s == INVALID_SOCKET) {
                lastCode = WSAGetLastError();
                break;
            }
            BOOL exclusive = TRUE;
            setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));

            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_port = htons(static_cast<u_short>(candidate));
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            if (bind(s, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0 && listen(s, 4) == 0) {
                listener = s;
                port_ = static_cast<uint16_t>(candidate);
                break;
            }
            lastCode = WSAGetLastError();
            closesocket(s);
        }
        if (listener == INVALID_SOCKET) {
            lastError_ = std::format("{}〜{} の番号で受けられませんでした（Winsock のエラー {}）",
                firstPort, static_cast<int>(firstPort) + attempts - 1, lastCode);
            ReleaseResources();
            return false;
        }
        listenSocket_ = static_cast<uintptr_t>(listener);

        wakeEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        listenEvent_ = WSACreateEvent();
        clientEvent_ = WSACreateEvent();
        if (!wakeEvent_ || listenEvent_ == WSA_INVALID_EVENT || clientEvent_ == WSA_INVALID_EVENT
            || WSAEventSelect(listener, listenEvent_, FD_ACCEPT) == SOCKET_ERROR) {
            lastError_ = std::format("待ち合わせの準備ができませんでした（Winsock のエラー {}）", WSAGetLastError());
            ReleaseResources();
            return false;
        }

        stopRequested_ = false;
        activeConnection_ = 0;
        recvBuffer_.clear();
        sendBuffer_.clear();
        sendOffset_ = 0;
        writeBlocked_ = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            inbound_.clear();
            outgoing_.clear();
            currentConnection_ = 0;
            outgoingOverflow_ = false;
        }
        thread_ = std::thread([this] { Run(); });
        return true;
    }

    void LocalServer::Stop()
    {
        if (thread_.joinable()) {
            stopRequested_ = true;
            SetEvent(wakeEvent_);
            thread_.join();
        }
        ReleaseResources();
    }

    void LocalServer::Send(uint32_t connection, std::string_view body)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (connection == 0 || connection != currentConnection_) {
                return;
            }
            if (outgoing_.size() + body.size() > kMaxOutgoingBytes) {
                outgoingOverflow_ = true;
            } else {
                outgoing_ += Frame(body);
            }
        }
        SetEvent(wakeEvent_);
    }

    std::vector<LocalServer::Inbound> LocalServer::TakeInbound()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Inbound> taken;
        taken.swap(inbound_);
        return taken;
    }

    void LocalServer::Run()
    {
        SetThreadDescription(GetCurrentThread(), L"RemoteControl");

        while (!stopRequested_) {
            const HANDLE handles[] = { wakeEvent_, listenEvent_, clientEvent_ };
            const DWORD count = (clientSocket_ != kNoSocket) ? 3 : 2;
            WaitForMultipleObjects(count, handles, FALSE, INFINITE);
            if (stopRequested_) {
                break;
            }

            AcceptPending();

            if (clientSocket_ != kNoSocket) {
                std::string reason;
                if (!ServiceClient(reason)) {
                    CloseClient(reason);
                }
            }
        }

        if (clientSocket_ != kNoSocket) {
            FlushBeforeStop();
            CloseClient("エディタが閉じます");
        }
    }

    void LocalServer::AcceptPending()
    {
        WSANETWORKEVENTS events{};
        if (WSAEnumNetworkEvents(AsSocket(listenSocket_), listenEvent_, &events) == SOCKET_ERROR
            || (events.lNetworkEvents & FD_ACCEPT) == 0) {
            return;
        }

        for (;;) {
            sockaddr_in peer{};
            int peerSize = sizeof(peer);
            const SOCKET s = accept(AsSocket(listenSocket_), reinterpret_cast<sockaddr*>(&peer), &peerSize);
            if (s == INVALID_SOCKET) {
                return;
            }
            if (peer.sin_family != AF_INET || peer.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) {
                closesocket(s);
                continue;
            }
            if (clientSocket_ != kNoSocket) {
                RejectBusy(static_cast<uintptr_t>(s));
                continue;
            }

            WSAResetEvent(clientEvent_);
            if (WSAEventSelect(s, clientEvent_, FD_READ | FD_WRITE | FD_CLOSE) == SOCKET_ERROR) {
                closesocket(s);
                continue;
            }
            BOOL noDelay = TRUE;
            setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));

            clientSocket_ = static_cast<uintptr_t>(s);
            recvBuffer_.clear();
            sendBuffer_.clear();
            sendOffset_ = 0;
            writeBlocked_ = false;

            std::lock_guard<std::mutex> lock(mutex_);
            activeConnection_ = ++connectionCounter_;
            currentConnection_ = activeConnection_;
            outgoing_.clear();
            outgoingOverflow_ = false;
            inbound_.push_back({ Inbound::Kind::Connected, activeConnection_, {} });
        }
    }

    void LocalServer::RejectBusy(uintptr_t socketValue)
    {
        const SOCKET s = AsSocket(socketValue);
        WSAEventSelect(s, nullptr, 0);
        u_long nonBlocking = 0;
        ioctlsocket(s, FIONBIO, &nonBlocking);
        const DWORD timeout = kBusySendTimeoutMs;
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));

        const std::string framed = Frame(busyBody_);
        send(s, framed.data(), static_cast<int>(framed.size()), 0);
        shutdown(s, SD_SEND);
        closesocket(s);
    }

    bool LocalServer::ServiceClient(std::string& reason)
    {
        WSANETWORKEVENTS events{};
        if (WSAEnumNetworkEvents(AsSocket(clientSocket_), clientEvent_, &events) == SOCKET_ERROR) {
            reason = std::format("つなぎの様子を読めませんでした（Winsock のエラー {}）", WSAGetLastError());
            return false;
        }
        if (events.lNetworkEvents & FD_WRITE) {
            writeBlocked_ = false;
        }
        if (!ReceiveAvailable(reason)) {
            return false;
        }
        if (events.lNetworkEvents & FD_CLOSE) {
            reason = "相手が閉じました";
            return false;
        }
        return SendAvailable(reason);
    }

    bool LocalServer::ReceiveAvailable(std::string& reason)
    {
        char chunk[kReceiveChunkBytes];
        for (;;) {
            const int received = recv(AsSocket(clientSocket_), chunk, static_cast<int>(sizeof(chunk)), 0);
            if (received > 0) {
                recvBuffer_.append(chunk, static_cast<size_t>(received));
                if (!ExtractMessages(reason)) {
                    return false;
                }
                continue;
            }
            if (received == 0) {
                reason = "相手が閉じました";
                return false;
            }
            const int code = WSAGetLastError();
            if (code == WSAEWOULDBLOCK) {
                return true;
            }
            reason = std::format("受け取りに失敗しました（Winsock のエラー {}）", code);
            return false;
        }
    }

    bool LocalServer::ExtractMessages(std::string& reason)
    {
        for (;;) {
            const size_t headerEnd = recvBuffer_.find("\r\n\r\n");
            if (headerEnd == std::string::npos) {
                if (recvBuffer_.size() > kMaxHeaderBytes) {
                    reason = "見出しが長すぎます（Content-Length: N と空行の後に本文を送ってください）";
                    return false;
                }
                return true;
            }
            if (headerEnd > kMaxHeaderBytes) {
                reason = "見出しが長すぎます";
                return false;
            }
            const std::optional<size_t> length = ParseContentLength(std::string_view(recvBuffer_).substr(0, headerEnd));
            if (!length) {
                reason = "見出しに Content-Length がありません";
                return false;
            }
            if (*length > kMaxBodyBytes) {
                reason = std::format("本文が大きすぎます（{} バイト）", *length);
                return false;
            }
            const size_t bodyStart = headerEnd + 4;
            if (recvBuffer_.size() - bodyStart < *length) {
                return true;
            }
            PushInbound(Inbound::Kind::Message, activeConnection_, recvBuffer_.substr(bodyStart, *length));
            recvBuffer_.erase(0, bodyStart + *length);
        }
    }

    bool LocalServer::SendAvailable(std::string& reason)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (outgoingOverflow_) {
                reason = "送り出しが溜まりすぎました（受け取り側が読んでいません）";
                return false;
            }
            if (!outgoing_.empty()) {
                sendBuffer_.erase(0, sendOffset_);
                sendOffset_ = 0;
                sendBuffer_ += outgoing_;
                outgoing_.clear();
            }
        }

        while (!writeBlocked_ && sendOffset_ < sendBuffer_.size()) {
            const int chunk = static_cast<int>(std::min<size_t>(sendBuffer_.size() - sendOffset_, kSendChunkBytes));
            const int sent = send(AsSocket(clientSocket_), sendBuffer_.data() + sendOffset_, chunk, 0);
            if (sent == SOCKET_ERROR) {
                const int code = WSAGetLastError();
                if (code == WSAEWOULDBLOCK) {
                    writeBlocked_ = true;
                    break;
                }
                reason = std::format("送り出しに失敗しました（Winsock のエラー {}）", code);
                return false;
            }
            sendOffset_ += static_cast<size_t>(sent);
        }
        if (sendOffset_ >= sendBuffer_.size()) {
            sendBuffer_.clear();
            sendOffset_ = 0;
        }
        return true;
    }

    void LocalServer::FlushBeforeStop()
    {
        const auto deadline = std::chrono::steady_clock::now() + kStopFlushTime;
        std::string reason;
        for (;;) {
            if (!SendAvailable(reason)) {
                return;
            }
            bool pending = sendOffset_ < sendBuffer_.size();
            {
                std::lock_guard<std::mutex> lock(mutex_);
                pending = pending || !outgoing_.empty();
            }
            if (!pending) {
                return;
            }
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now());
            if (remaining.count() <= 0) {
                return;
            }
            WaitForSingleObject(clientEvent_, static_cast<DWORD>(remaining.count()));
            WSANETWORKEVENTS events{};
            if (WSAEnumNetworkEvents(AsSocket(clientSocket_), clientEvent_, &events) == SOCKET_ERROR
                || (events.lNetworkEvents & FD_CLOSE)) {
                return;
            }
            if (events.lNetworkEvents & FD_WRITE) {
                writeBlocked_ = false;
            }
        }
    }

    void LocalServer::CloseClient(const std::string& reason)
    {
        if (clientSocket_ == kNoSocket) {
            return;
        }
        const SOCKET s = AsSocket(clientSocket_);
        shutdown(s, SD_SEND);
        closesocket(s);
        clientSocket_ = kNoSocket;
        WSAResetEvent(clientEvent_);
        recvBuffer_.clear();
        sendBuffer_.clear();
        sendOffset_ = 0;
        writeBlocked_ = false;

        std::lock_guard<std::mutex> lock(mutex_);
        inbound_.push_back({ Inbound::Kind::Disconnected, activeConnection_, reason });
        currentConnection_ = 0;
        activeConnection_ = 0;
        outgoing_.clear();
        outgoingOverflow_ = false;
    }

    void LocalServer::ReleaseResources()
    {
        if (listenSocket_ != kNoSocket) {
            closesocket(AsSocket(listenSocket_));
            listenSocket_ = kNoSocket;
        }
        if (clientEvent_ && clientEvent_ != WSA_INVALID_EVENT) {
            WSACloseEvent(clientEvent_);
        }
        clientEvent_ = nullptr;
        if (listenEvent_ && listenEvent_ != WSA_INVALID_EVENT) {
            WSACloseEvent(listenEvent_);
        }
        listenEvent_ = nullptr;
        if (wakeEvent_) {
            CloseHandle(wakeEvent_);
            wakeEvent_ = nullptr;
        }
        if (wsaStarted_) {
            WSACleanup();
            wsaStarted_ = false;
        }
    }

    void LocalServer::PushInbound(Inbound::Kind kind, uint32_t connection, std::string text)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        inbound_.push_back({ kind, connection, std::move(text) });
    }

    std::string LocalServer::Frame(std::string_view body)
    {
        std::string framed = std::format("Content-Length: {}\r\n\r\n", body.size());
        framed += body;
        return framed;
    }
}
