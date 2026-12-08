#include "pch.h"
#include "Logger.h"
#include "Utility/Path/ProjectPaths.h"
#include "Utility/Profiler/ProfileZone.h"
#include "Utility/String/Utf8.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <vector>
#include <algorithm>

#include <spdlog/async.h>
#include <spdlog/sinks/rotating_file_sink.h>

//========================================
// コールバックSink - ConsoleUI転送用
//========================================

namespace
{
    /// @brief バッファリングされたログメッセージ
    struct BufferedLogEntry {
        CoreEngine::LogLevel level;
        std::string category;
        std::string message;
    };

    /// @brief コールバック関数でログを転送するspdlogカスタムSink
    /// コールバック未接続時はメッセージをバッファリングし、接続時に一括転送する
    class callback_sink_mt : public spdlog::sinks::base_sink<std::mutex> {
    public:
        using CallbackFn = std::function<void(CoreEngine::LogLevel, const std::string&, const std::string&)>;

        void set_callback(CallbackFn fn)
        {
            std::lock_guard<std::mutex> lock(callback_mutex_);
            callback_ = std::move(fn);

            // バッファに溜まったメッセージを一括転送
            if (callback_) {
                for (const auto& entry : buffer_) {
                    callback_(entry.level, entry.category, entry.message);
                }
                buffer_.clear();
            }
        }

        void clear_callback()
        {
            std::lock_guard<std::mutex> lock(callback_mutex_);
            callback_ = nullptr;
        }

    protected:
        void sink_it_(const spdlog::details::log_msg& msg) override
        {
            std::lock_guard<std::mutex> lock(callback_mutex_);

            // spdlogレベルをエンジンLogLevelに変換
            CoreEngine::LogLevel level = CoreEngine::LogLevel::Info;
            switch (msg.level) {
            case spdlog::level::trace:
            case spdlog::level::debug:
                level = CoreEngine::LogLevel::Debug;
                break;
            case spdlog::level::info:
                level = CoreEngine::LogLevel::Info;
                break;
            case spdlog::level::warn:
                level = CoreEngine::LogLevel::Warn;
                break;
            case spdlog::level::err:
            case spdlog::level::critical:
                level = CoreEngine::LogLevel::Error;
                break;
            default:
                break;
            }

            // カテゴリとメッセージを個別に転送
            std::string category(msg.logger_name.begin(), msg.logger_name.end());
            std::string payload(msg.payload.begin(), msg.payload.end());

            if (callback_) {
                callback_(level, category, payload);
            } else {
                // コールバック未接続時はバッファに蓄積
                if (buffer_.size() < kMaxBufferSize) {
                    buffer_.push_back({ level, std::move(category), std::move(payload) });
                }
            }
        }

        void flush_() override {}

    private:
        static constexpr size_t kMaxBufferSize = 2048;
        CallbackFn callback_;
        std::vector<BufferedLogEntry> buffer_;
        std::mutex callback_mutex_;
    };

#ifdef CORE_EDITOR
    /// @brief 警告とエラーを出来事の控えへ残し、Tracy がつないでいれば時間軸へも送る spdlog の Sink
    class profiler_sink_mt : public spdlog::sinks::base_sink<std::mutex> {
    protected:
        void sink_it_(const spdlog::details::log_msg& msg) override
        {
            if (msg.level < spdlog::level::warn) {
                return;
            }
            const bool isError = msg.level >= spdlog::level::err;
            std::string text(msg.logger_name.begin(), msg.logger_name.end());
            text += ": ";
            text.append(msg.payload.begin(), msg.payload.end());
            if (text.size() > kMaxMessageBytes) {
                // UTF-8 の文字の途中で切らない
                size_t size = kMaxMessageBytes;
                while (size > 0 && (static_cast<unsigned char>(text[size]) & 0xC0) == 0x80) {
                    --size;
                }
                text.resize(size);
            }
            ::CoreEngine::ProfileEvents::RecordLog(
                isError ? ::CoreEngine::ProfileEvents::Kind::Error : ::CoreEngine::ProfileEvents::Kind::Warning, msg.time, text);
            if (!CORE_PROFILE_IS_CONNECTED()) {
                return;
            }
            if (isError) {
                CORE_PROFILE_LOG(Error, text.data(), text.size());
            } else {
                CORE_PROFILE_LOG(Warning, text.data(), text.size());
            }
        }

        void flush_() override {}

    private:
        static constexpr size_t kMaxMessageBytes = 4096;
    };

    /// @brief 全ロガーで共有する、出来事の控えと Tracy 向けの Sink
    spdlog::sink_ptr ProfilerSink()
    {
        static const spdlog::sink_ptr sink = std::make_shared<profiler_sink_mt>();
        return sink;
    }

    /// @brief 書き出されたログを Logger::AddListener で足された処理へ渡す spdlog の Sink
    class listener_sink_mt : public spdlog::sinks::base_sink<std::mutex> {
    public:
        using ListenerFn = std::function<void(const ::CoreEngine::Logger::Record&)>;

        int add(ListenerFn listener)
        {
            std::lock_guard<std::mutex> lock(listenersMutex_);
            const int id = ++nextId_;
            listeners_.push_back({ id, std::move(listener) });
            return id;
        }

        void remove(int id)
        {
            std::lock_guard<std::mutex> lock(listenersMutex_);
            std::erase_if(listeners_, [id](const Entry& entry) { return entry.id == id; });
        }

    protected:
        void sink_it_(const spdlog::details::log_msg& msg) override
        {
            std::lock_guard<std::mutex> lock(listenersMutex_);
            if (listeners_.empty()) {
                return;
            }
            const ::CoreEngine::Logger::Record record{
                msg.time,
                ToLogLevel(msg.level),
                std::string_view(msg.logger_name.data(), msg.logger_name.size()),
                std::string_view(msg.payload.data(), msg.payload.size()),
            };
            for (const Entry& entry : listeners_) {
                entry.listener(record);
            }
        }

        void flush_() override {}

    private:
        struct Entry
        {
            int id = 0;
            ListenerFn listener;
        };

        static ::CoreEngine::LogLevel ToLogLevel(spdlog::level::level_enum level)
        {
            switch (level) {
            case spdlog::level::trace:    return ::CoreEngine::LogLevel::Trace;
            case spdlog::level::debug:    return ::CoreEngine::LogLevel::Debug;
            case spdlog::level::warn:     return ::CoreEngine::LogLevel::Warn;
            case spdlog::level::err:      return ::CoreEngine::LogLevel::Error;
            case spdlog::level::critical: return ::CoreEngine::LogLevel::Critical;
            default:                      return ::CoreEngine::LogLevel::Info;
            }
        }

        std::mutex listenersMutex_;
        std::vector<Entry> listeners_;
        int nextId_ = 0;
    };

    /// @brief 全ロガーで共有する、ログを受け取る処理への Sink
    const std::shared_ptr<listener_sink_mt>& ListenerSink()
    {
        static const std::shared_ptr<listener_sink_mt> sink = std::make_shared<listener_sink_mt>();
        return sink;
    }
#endif
}

//========================================
// Logger 実装
//========================================


namespace CoreEngine
{
    namespace
    {
        constexpr const char* kLogPattern = "[%Y-%m-%d %H:%M:%S.%e] [tid:%t] [%n] [%^%l%$] %v";
    }

    spdlog::level::level_enum Logger::ToSpdLevel(LogLevel level)
    {
        switch (level) {
        case LogLevel::Trace:
            return spdlog::level::trace;
        case LogLevel::Debug:
            return spdlog::level::debug;
        case LogLevel::Info:
            return spdlog::level::info;
        case LogLevel::Warn:
            return spdlog::level::warn;
        case LogLevel::Error:
            return spdlog::level::err;
        case LogLevel::Critical:
            return spdlog::level::critical;
        default:
            return spdlog::level::info;
        }
    }

    Logger& Logger::GetInstance()
    {
        static Logger instance;
        return instance;
    }

    Logger::Logger()
    {
        // フレーム時間サンプル配列を初期化
        frameTimeSamples_.resize(kMaxFrameSamples, 0.0);
    }

    Logger::~Logger()
    {
        Shutdown();
    }

    void Logger::Initialize()
    {
        std::lock_guard<std::mutex> lock(loggerMutex_);

        if (isInitialized_) {
            return;
        }

        isShuttingDown_ = false;

        // ログの置き場（開いているプロジェクトの Intermediate/Logs）を用意し、古いログを消す
        logRoot_ = ProjectPaths::Intermediate("Logs");
        std::error_code logDirError;
        std::filesystem::create_directories(logRoot_, logDirError);
        CleanupOldLogFiles();

        // カレントディレクトリを確認（ログフォルダが想定外の場所に作成されるトラブルを防ぐ）
        {
            std::string cwd = std::filesystem::current_path().string();
            OutputDebugStringA(("[Logger] current working directory: " + cwd + "\n").c_str());
        }

        // 非同期ロギング用のグローバルスレッドプールを初期化する。
        if (!spdlog::thread_pool()) {
            spdlog::init_thread_pool(kAsyncQueueSize, kAsyncThreadCount);
        }

        // ログパターンを設定（時刻/スレッドID/カテゴリ/ログレベル/メッセージ）
        spdlog::set_pattern(kLogPattern);

        // 通常時は定期フラッシュ、重大ログはflush_on(err)で即時フラッシュする。
        spdlog::flush_every(std::chrono::seconds(2));

        // ビルドタイムスタンプを確定（遅延生成ロガーでも同じ値を使う）
        auto now = std::chrono::system_clock::now();
        auto nowSeconds = std::chrono::time_point_cast<std::chrono::seconds>(now);
        std::chrono::zoned_time localTime{ std::chrono::current_zone(), nowSeconds };
        buildTimestamp_ = std::format("{:%Y%m%d_%H%M%S}", localTime);

        // コンソールUI転送用Sinkを先行作成（コールバック未接続でもバッファリングする）
        if (!consoleSink_) {
            consoleSink_ = std::make_shared<callback_sink_mt>();
        }

        isInitialized_ = true;
    }

    void Logger::Shutdown()
    {
        std::unordered_map<std::string, std::shared_ptr<spdlog::logger>> localLoggers;

        {
            std::lock_guard<std::mutex> lock(loggerMutex_);
            if (!isInitialized_ && isShuttingDown_) {
                return;
            }

            isShuttingDown_ = true;
            isInitialized_ = false;
            localLoggers = std::move(loggers_);
            loggers_.clear();
        }

        for (auto& [key, logger] : localLoggers) {
            if (logger) {
                logger->flush();
            }
        }

        // 非同期ロガーの登録解除後にスレッドプールを終了する。
        spdlog::drop_all();
        spdlog::shutdown();
    }

    void Logger::Flush()
    {
        std::vector<std::shared_ptr<spdlog::logger>> snapshot;
        {
            std::lock_guard<std::mutex> lock(loggerMutex_);
            if (!isInitialized_) {
                return;
            }
            snapshot.reserve(loggers_.size());
            for (auto& [key, logger] : loggers_) {
                if (logger) {
                    snapshot.push_back(logger);
                }
            }
        }

        // flush はロックの外で行う。非同期ロガーの flush はワーカーが
        // 処理し終えるまで待つので、loggerMutex_ を持ったまま呼ぶと
        // ログを出そうとした他スレッドを巻き込んで止まる
        for (auto& logger : snapshot) {
            logger->flush();
        }
    }

    void Logger::Log(const std::wstring& message, LogLevel level, LogCategory category, SubCategory subCategory)
    {
        Log(WideToUtf8(message), level, category, subCategory);
    }

    void Logger::Log(const std::string& message, LogLevel level, LogCategory category, SubCategory subCategory)
    {
        auto logger = GetLogger(category, subCategory);
        if (!logger) {
            return;
        }

        // LogLevelをspdlogレベルへ変換して一元的に出力する。
        logger->log(ToSpdLevel(level), message);
    }

    std::shared_ptr<spdlog::logger> Logger::GetLogger(LogCategory category, SubCategory subCategory)
    {
        std::lock_guard<std::mutex> lock(loggerMutex_);

        if (!isInitialized_ || isShuttingDown_) {
            return nullptr;
        }

        std::string key = BuildLoggerKey(category, subCategory);

        auto it = loggers_.find(key);
        if (it != loggers_.end()) {
            return it->second;
        }

        // 未生成のロガーは遅延生成する
        std::string categoryName = CategoryToString(category);
        const bool hasSub = (subCategory.value != nullptr && subCategory.value[0] != '\0');
        std::string loggerName   = hasSub ? (categoryName + "/" + subCategory.value) : categoryName;

        // ログファイルのディレクトリ・パスを構築
        std::filesystem::path logDirPath = logRoot_ / categoryName;
        if (hasSub) {
            logDirPath /= subCategory.value;
        }
        const std::string logDir = PathToUtf8(logDirPath);

        std::error_code ec;
        std::filesystem::create_directories(logDirPath, ec);
        if (ec) {
            // フォルダ作成失敗時は OutputDebugString で通知（ロガー未生成なので直接出力）
            std::string msg = "[Logger] create_directories failed: " + logDir + " -> " + ec.message() + "\n";
            OutputDebugStringA(msg.c_str());
            return nullptr;
        }

        std::string fileName = (hasSub ? std::string(subCategory.value) : categoryName) + "_" + buildTimestamp_ + ".log";
        const std::filesystem::path logFilePath = logDirPath / Utf8ToPath(fileName);

        auto logger = CreateLogger(loggerName, logFilePath, GetDefaultCategoryLevel(category));
        loggers_[key] = logger;
        return logger;
    }


    std::string Logger::CategoryToString(LogCategory category) const
    {
        switch (category) {
        case LogCategory::General:   return "General";
        case LogCategory::Graphics:  return "Graphics";
        case LogCategory::Audio:     return "Audio";
        case LogCategory::Input:     return "Input";
        case LogCategory::System:    return "System";
        case LogCategory::Game:      return "Game";
        case LogCategory::Resource:  return "Resource";
        case LogCategory::Shader:    return "Shader";
        case LogCategory::Script:    return "Script";
        default:                     return "Unknown";
        }
    }

    std::string Logger::BuildLoggerKey(LogCategory category, SubCategory subCategory) const
    {
        std::string key = CategoryToString(category);
        if (subCategory.value != nullptr && subCategory.value[0] != '\0') {
            key += "/";
            key += subCategory.value;
        }
        return key;
    }

    std::shared_ptr<spdlog::logger> Logger::CreateLogger(
        const std::string& loggerName,
        const std::filesystem::path& logFilePath,
        spdlog::level::level_enum defaultLevel)
    {
        // シンクの作成（ローテーションファイル + コンソールUI転送 + Tracy + ログを受け取る処理）
        std::vector<spdlog::sink_ptr> sinks;
        sinks.reserve(4);

        // ファイルサイズが上限を超えたらローテーションする。ファイル名はワイド文字で渡す
        auto rotatingFileSink = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(
            logFilePath.wstring(),
            kMaxLogFileSizeBytes,
            kMaxLogFiles);
        sinks.push_back(rotatingFileSink);

        // VS の Output ウィンドウへの出力は行わない（ログはファイルへのみ出力する）

        // コンソールUI転送Sinkが存在すれば追加
        if (consoleSink_) {
            sinks.push_back(consoleSink_);
        }
#ifdef CORE_EDITOR
        sinks.push_back(ProfilerSink());
        sinks.push_back(ListenerSink());
#endif

        // ロガーを非同期モードで作成する（高頻度ログでメイン処理を止めにくくする）。
        auto logger = std::make_shared<spdlog::async_logger>(
            loggerName,
            sinks.begin(),
            sinks.end(),
            spdlog::thread_pool(),
            spdlog::async_overflow_policy::overrun_oldest);

        logger->set_level(defaultLevel);
        logger->set_pattern(kLogPattern);
        logger->flush_on(spdlog::level::err);  // エラー時は即座にフラッシュ

        return logger;
    }

    spdlog::level::level_enum Logger::GetDefaultCategoryLevel(LogCategory category)
    {
        switch (category) {
        case LogCategory::System:
        case LogCategory::Graphics:
        case LogCategory::Resource:
        case LogCategory::Shader:
            return spdlog::level::debug;
        case LogCategory::General:
        case LogCategory::Game:
        case LogCategory::Audio:
        case LogCategory::Input:
        case LogCategory::Script:
        default:
            return spdlog::level::info;
        }
    }

    void Logger::SetConsoleCallback(std::function<void(LogLevel, const std::string&, const std::string&)> callback)
    {
        std::lock_guard<std::mutex> lock(loggerMutex_);

        // 初回作成
        if (!consoleSink_) {
            consoleSink_ = std::make_shared<callback_sink_mt>();
        }

        // コールバックを設定
        auto* sink = static_cast<callback_sink_mt*>(consoleSink_.get());
        sink->set_callback(std::move(callback));

        // 既存の全ロガーにSinkを追加（まだ追加されていない場合）
        for (auto& [key, logger] : loggers_) {
            if (!logger) continue;
            auto& sinks = logger->sinks();
            bool found = false;
            for (const auto& s : sinks) {
                if (s == consoleSink_) { found = true; break; }
            }
            if (!found) {
                sinks.push_back(consoleSink_);
            }
        }
    }

    void Logger::ClearConsoleCallback()
    {
        std::lock_guard<std::mutex> lock(loggerMutex_);
        if (consoleSink_) {
            auto* sink = static_cast<callback_sink_mt*>(consoleSink_.get());
            sink->clear_callback();
        }
    }

#ifdef CORE_EDITOR
    int Logger::AddListener(std::function<void(const Record&)> listener)
    {
        return ListenerSink()->add(std::move(listener));
    }

    void Logger::RemoveListener(int id)
    {
        ListenerSink()->remove(id);
    }
#endif

    void Logger::CleanupOldLogFiles()
    {
        std::error_code existsError;
        if (!std::filesystem::exists(logRoot_, existsError)) {
            return;
        }

        // ログの根を再帰的にスキャンし、ディレクトリごとに古いログを削除する。
        // サブカテゴリ対応で "Graphics/Device" のような階層も自動的に処理される。
        for (const auto& dirEntry : std::filesystem::recursive_directory_iterator(logRoot_)) {
            if (!dirEntry.is_directory()) {
                continue;
            }

            std::vector<std::filesystem::directory_entry> logFiles;

            // ディレクトリ直下の .log ファイルのみ収集（再帰はしない）
            for (const auto& entry : std::filesystem::directory_iterator(dirEntry)) {
                if (entry.is_regular_file() && entry.path().extension() == ".log") {
                    logFiles.push_back(entry);
                }
            }

            // 上限以下なら何もしない
            if (logFiles.size() <= kMaxLogFiles) {
                continue;
            }

            // 更新日時が新しい順にソートして古いものを削除
            std::sort(logFiles.begin(), logFiles.end(),
                [](const auto& a, const auto& b) {
                    return std::filesystem::last_write_time(a) > std::filesystem::last_write_time(b);
                });

            for (size_t i = kMaxLogFiles; i < logFiles.size(); ++i) {
                std::filesystem::remove(logFiles[i]);
            }
        }
    }

    std::wstring Logger::Utf8ToWide(const std::string& str)
    {
        return CoreEngine::Utf8ToWide(str);
    }

    std::string Logger::WideToUtf8(const std::wstring& str)
    {
        return CoreEngine::WideToUtf8(str);
    }

    std::string Logger::PathToUtf8(const std::filesystem::path& path)
    {
        // path の内部表現はワイドなので、UTF-8 へ直接変換する。
        // 区切りは読みやすさとキーの安定のため '/' に正規化する。
        return WideToUtf8(path.generic_wstring());
    }

    std::filesystem::path Logger::Utf8ToPath(const std::string& utf8Path)
    {
        // UTF-8 のままワイドへ起こしてから path にする。
        // std::filesystem::path(std::string) は ANSI として解釈するので使わない。
        return std::filesystem::path(Utf8ToWide(utf8Path));
    }
}
