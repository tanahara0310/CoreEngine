#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

/// @file
/// @brief 同じ PC の中からだけつなげる TCP の口

namespace CoreEngine::Editor
{
    /// @brief 127.0.0.1 だけで受ける TCP の口（つなぎは同時に 1 本）
    /// @details 受け取りと送り出しは専用のスレッドで行い、届いた文は TakeInbound で取り出す。
    ///          1 通は「Content-Length: N\r\n\r\n」の後に N バイトの本文が続く形。
    class LocalServer
    {
    public:
        /// @brief 届いた出来事
        struct Inbound
        {
            enum class Kind
            {
                Connected,     ///< つながった
                Message,       ///< 1 通届いた（text が本文）
                Disconnected,  ///< 切れた（text が理由）
            };

            Kind kind = Kind::Message;
            uint32_t connection = 0;  ///< つなぎの番号（1 から）
            std::string text;
        };

        LocalServer() = default;
        ~LocalServer();

        LocalServer(const LocalServer&) = delete;
        LocalServer& operator=(const LocalServer&) = delete;

        /// @brief 受け始める
        /// @param firstPort 最初に試す番号
        /// @param attempts 空きを探す数（firstPort から 1 ずつ進める）
        /// @param busyBody 2 本目がつないできたときに送ってから閉じる本文
        /// @return 受け始められたら true（だめなら GetLastError に理由）
        bool Start(uint16_t firstPort, int attempts, std::string busyBody);

        /// @brief 受けるのをやめる（送り残しは少しだけ待ってから閉じる）
        void Stop();

        bool IsRunning() const noexcept { return thread_.joinable(); }

        /// @brief 受けている番号
        uint16_t GetPort() const noexcept { return port_; }

        /// @brief Start がだめだった理由
        const std::string& GetLastError() const noexcept { return lastError_; }

        /// @brief 本文を 1 通送る（connection が今のつなぎでなければ捨てる）
        void Send(uint32_t connection, std::string_view body);

        /// @brief 届いた出来事を届いた順に取り出す
        std::vector<Inbound> TakeInbound();

    private:
        void Run();

        /// @brief 受けたつなぎを今のつなぎにする（既にあれば busyBody を送って閉じる）
        void AcceptPending();

        /// @brief 2 本目のつなぎへ busyBody を送って閉じる
        void RejectBusy(uintptr_t socket);

        /// @brief 今のつなぎの出来事を見て、読めるだけ読み、送れるだけ送る
        /// @return 続けられなければ false（理由は reason）
        bool ServiceClient(std::string& reason);

        /// @brief 今のつなぎから読めるだけ読み、そろった文を inbound_ へ積む
        /// @return 続けられなければ false（理由は reason）
        bool ReceiveAvailable(std::string& reason);

        /// @brief 送り残しを送れるだけ送る
        /// @return 続けられなければ false（理由は reason）
        bool SendAvailable(std::string& reason);

        /// @brief recvBuffer_ からそろった文を取り出す
        /// @return 形が壊れていれば false（理由は reason）
        bool ExtractMessages(std::string& reason);

        /// @brief 止める前に、送り残しを決まった時間だけ待って送る
        void FlushBeforeStop();

        /// @brief 今のつなぎを閉じて Disconnected を積む
        void CloseClient(const std::string& reason);

        /// @brief 受ける口とイベントを閉じる
        void ReleaseResources();

        void PushInbound(Inbound::Kind kind, uint32_t connection, std::string text);

        static std::string Frame(std::string_view body);

        std::thread thread_;
        std::atomic<bool> stopRequested_ = false;

        // 以下の SOCKET と HANDLE は Windows の型を見せないために整数で持つ
        uintptr_t listenSocket_ = ~uintptr_t(0);
        uintptr_t clientSocket_ = ~uintptr_t(0);
        void* wakeEvent_ = nullptr;
        void* listenEvent_ = nullptr;
        void* clientEvent_ = nullptr;
        bool wsaStarted_ = false;

        uint16_t port_ = 0;
        std::string lastError_;
        std::string busyBody_;

        // 受け取りのスレッドだけが触る
        uint32_t activeConnection_ = 0;
        std::string recvBuffer_;
        std::string sendBuffer_;
        size_t sendOffset_ = 0;
        bool writeBlocked_ = false;

        // スレッドの間で受け渡す
        std::mutex mutex_;
        std::vector<Inbound> inbound_;
        std::string outgoing_;
        uint32_t currentConnection_ = 0;
        uint32_t connectionCounter_ = 0;
        bool outgoingOverflow_ = false;
    };
}
