#pragma once
#include <Windows.h>
#include <memory>
#include <string>
#include <unordered_map>
#include <chrono>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/details/null_mutex.h>
#include <spdlog/sinks/base_sink.h>

namespace CoreEngine
{

    /// @brief ログカテゴリ（大分類）
    enum class LogCategory {
        General,    // 一般
        Graphics,   // グラフィックス
        Audio,      // オーディオ
        Input,      // 入力
        System,     // システム
        Game,       // ゲームロジック
        Resource,   // リソース管理
        Shader,     // シェーダー
        Script,     // スクリプト
    };

    /// @brief サブカテゴリを表す型
    /// const char* と spdlog::format_string_t のオーバーロード競合を防ぐためのラッパー
    struct SubCategory
    {
        constexpr SubCategory() = default;
        constexpr explicit SubCategory(const char* name) : value(name) {}
        const char* value = "";
    };

    /// @brief ログサブカテゴリ定数
    /// LogCategory と組み合わせて、より細かいログファイルに分類する
    namespace LogSubCategory
    {
        // Graphics
        inline constexpr SubCategory Device        { "Device" };
        inline constexpr SubCategory Heap          { "Heap" };
        inline constexpr SubCategory RenderTarget  { "RenderTarget" };
        inline constexpr SubCategory Pipeline      { "Pipeline" };
        inline constexpr SubCategory Command       { "Command" };
        inline constexpr SubCategory SwapChain     { "SwapChain" };
        inline constexpr SubCategory Texture       { "Texture" };
        inline constexpr SubCategory Buffer        { "Buffer" };
        inline constexpr SubCategory Shader        { "Shader" };
        inline constexpr SubCategory Barrier       { "Barrier" };

        // System
        inline constexpr SubCategory Window        { "Window" };
        inline constexpr SubCategory Thread        { "Thread" };
        inline constexpr SubCategory Memory        { "Memory" };
        inline constexpr SubCategory File          { "File" };

        // Game
        inline constexpr SubCategory Scene         { "Scene" };
        inline constexpr SubCategory Object        { "Object" };
        inline constexpr SubCategory Component     { "Component" };
        inline constexpr SubCategory Physics       { "Physics" };

        // Resource
        inline constexpr SubCategory Mesh          { "Mesh" };
        inline constexpr SubCategory Material      { "Material" };
        inline constexpr SubCategory Animation     { "Animation" };

        // Audio
        inline constexpr SubCategory Playback      { "Playback" };
        inline constexpr SubCategory Mixer         { "Mixer" };
    } // namespace LogSubCategory

    /// @brief ログレベル（spdlogと互換性のある定義）
    enum class LogLevel {
        Trace,
        Debug,
        Info,
        Warn,
        Error,
        Critical,

        // 既存コード互換のための別名
        INFO = Info,
        WARNING = Warn
    };

    /// @brief ログシステム - spdlogベースのカテゴリ別ログ管理
    class Logger {
    public:
        /// @brief ログのインスタンスを取得
        static Logger& GetInstance();

        /// @brief ログシステムの初期化
        void Initialize();

        /// @brief ログシステムの明示的終了処理（非同期スレッドを安全に停止）
        void Shutdown();

        /// @brief 全ロガーの保留分をディスクへ書き出す（完了まで待つ）
        /// @details ロガーは非同期なので、キューに積んだだけの行はプロセスが
        ///          異常終了すると丸ごと消える。落ちる直前に必ず呼ぶこと。
        ///          flush_on(err) は「ワーカーがそのメッセージを処理したとき」に
        ///          効くだけで、処理される前に死ねば意味が無い。
        void Flush();

        /// @brief ログレベルを指定して出力
        /// @param message ログメッセージ
        /// @param level ログレベル
        /// @param category ログカテゴリ
        /// @param subCategory サブカテゴリ（省略時は大カテゴリのみ）
        void Log(const std::string& message, LogLevel level = LogLevel::INFO,
                 LogCategory category = LogCategory::General, SubCategory subCategory = {});

        /// @brief wstring対応ログ出力
        /// @param message ログメッセージ（wstring）
        /// @param level ログレベル
        /// @param category ログカテゴリ
        /// @param subCategory サブカテゴリ（省略時は大カテゴリのみ）
        void Log(const std::wstring& message, LogLevel level = LogLevel::INFO,
                 LogCategory category = LogCategory::General, SubCategory subCategory = {});

        /// @brief フォーマット付きログ出力（呼び出し側の手動文字列構築を削減）
        template <typename... Args>
        void Logf(LogLevel level, LogCategory category, spdlog::format_string_t<Args...> fmt, Args&&... args)
        {
            auto spd = GetLogger(category);
            if (!spd) { return; }
            spd->log(ToSpdLevel(level), fmt, std::forward<Args>(args)...);
        }

        /// @brief サブカテゴリ指定版フォーマット付きログ出力
        template <typename... Args>
        void Logf(LogLevel level, LogCategory category, SubCategory subCategory,
                  spdlog::format_string_t<Args...> fmt, Args&&... args)
        {
            auto spd = GetLogger(category, subCategory);
            if (!spd) { return; }
            spd->log(ToSpdLevel(level), fmt, std::forward<Args>(args)...);
        }

        /// @brief よく使うInfoログの簡易API（カテゴリ未指定時はGeneral）
        template <typename... Args>
        void Infof(spdlog::format_string_t<Args...> fmt, Args&&... args)
        {
            Logf(LogLevel::Info, LogCategory::General, fmt, std::forward<Args>(args)...);
        }

        /// @brief よく使うInfoログの簡易API（カテゴリ指定版）
        template <typename... Args>
        void Infof(LogCategory category, spdlog::format_string_t<Args...> fmt, Args&&... args)
        {
            Logf(LogLevel::Info, category, fmt, std::forward<Args>(args)...);
        }

        /// @brief よく使うInfoログの簡易API（サブカテゴリ指定版）
        template <typename... Args>
        void Infof(LogCategory category, SubCategory subCategory,
                   spdlog::format_string_t<Args...> fmt, Args&&... args)
        {
            Logf(LogLevel::Info, category, subCategory, fmt, std::forward<Args>(args)...);
        }

        /// @brief よく使うWarnログの簡易API（カテゴリ指定版）
        template <typename... Args>
        void Warnf(LogCategory category, spdlog::format_string_t<Args...> fmt, Args&&... args)
        {
            Logf(LogLevel::Warn, category, fmt, std::forward<Args>(args)...);
        }

        /// @brief よく使うWarnログの簡易API（サブカテゴリ指定版）
        template <typename... Args>
        void Warnf(LogCategory category, SubCategory subCategory,
                   spdlog::format_string_t<Args...> fmt, Args&&... args)
        {
            Logf(LogLevel::Warn, category, subCategory, fmt, std::forward<Args>(args)...);
        }

        /// @brief よく使うErrorログの簡易API（カテゴリ指定版）
        template <typename... Args>
        void Errorf(LogCategory category, spdlog::format_string_t<Args...> fmt, Args&&... args)
        {
            Logf(LogLevel::Error, category, fmt, std::forward<Args>(args)...);
        }

        /// @brief よく使うErrorログの簡易API（サブカテゴリ指定版）
        template <typename... Args>
        void Errorf(LogCategory category, SubCategory subCategory,
                    spdlog::format_string_t<Args...> fmt, Args&&... args)
        {
            Logf(LogLevel::Error, category, subCategory, fmt, std::forward<Args>(args)...);
        }

        /// @brief カテゴリ別ロガーを取得（サブカテゴリ省略時は大カテゴリのみ）
        /// @param category ログカテゴリ
        /// @param subCategory サブカテゴリ（省略可）
        /// @return spdlogロガーの共有ポインタ
        std::shared_ptr<spdlog::logger> GetLogger(LogCategory category, SubCategory subCategory = {});


        //========================================
        // 文字列変換ユーティリティ
        //========================================
        // ログ本文の UTF-8 変換専用。ファイルパスをここへ通してはいけない
        // （path::string() は ANSI なので非 ASCII パスが壊れる）。
        // UTF-8 パスを要求するライブラリ（Assimp）へ渡すときだけ WideToUtf8(path.wstring()) を使う。

        /// @brief UTF-8 の narrow 文字列を wstring へ変換する（ログ本文用）
        std::wstring Utf8ToWide(const std::string& str);

        /// @brief wstring を UTF-8 の narrow 文字列へ変換する（ログ本文用）
        std::string WideToUtf8(const std::wstring& str);

        //========================================
        // パス ⇄ 文字列 の変換
        //========================================
        // パスは std::filesystem::path で運び、std::string は UTF-8 テキストとして扱う。
        // 直接 path::string() を使うと ANSI コードページで変換され UTF-8 の世界と食い違う。

        /// @brief パスを UTF-8 文字列にする（ログ・キー・アセット要求名用）
        std::string PathToUtf8(const std::filesystem::path& path);

        /// @brief UTF-8 文字列をパスにする
        std::filesystem::path Utf8ToPath(const std::string& utf8Path);

        /// @brief コンソールUI転送用コールバックを設定
        /// @param callback ログレベルとメッセージを受け取るコールバック
        void SetConsoleCallback(std::function<void(LogLevel, const std::string&, const std::string&)> callback);

        /// @brief コンソールUI転送用コールバックを解除
        void ClearConsoleCallback();

#ifdef CORE_EDITOR
        /// @brief 書き出されたログの 1 行（受け取る処理の中だけ有効）
        struct Record
        {
            std::chrono::system_clock::time_point time;
            LogLevel level = LogLevel::Info;
            std::string_view category;  ///< "Script" や "Graphics/Heap"
            std::string_view text;
        };

        /// @brief 全ロガーの出力を受け取る処理を足す
        /// @details ログのワーカースレッドから呼ばれる。中でログを出さないこと
        /// @return 外すときに渡す番号
        int AddListener(std::function<void(const Record&)> listener);

        /// @brief AddListener で足した処理を外す（戻った後は呼ばれない）
        void RemoveListener(int id);
#endif

    private:
        static const size_t kMaxLogFiles = 10; // 最大ログファイル数
        static const size_t kMaxLogFileSizeBytes = 10 * 1024 * 1024; // 1ファイルあたりの最大サイズ（10MB）
        static const size_t kAsyncQueueSize = 8192; // 非同期キューサイズ
        static const size_t kAsyncThreadCount = 1; // 非同期ワーカースレッド数
        static const size_t kMaxFrameSamples = 120; // フレーム時間サンプル数（2秒分 @ 60fps）

        // "Category" or "Category/SubCategory" をキーとするロガー管理（遅延生成）
        std::unordered_map<std::string, std::shared_ptr<spdlog::logger>> loggers_;
        mutable std::mutex loggerMutex_;
        bool isInitialized_ = false;
        bool isShuttingDown_ = false;

        // ビルドタイムスタンプ（Initialize 時に確定し、遅延生成ロガーでも同じ値を使う）
        std::string buildTimestamp_;

        // ログの置き場（Initialize 時に開いているプロジェクトから決める）
        std::filesystem::path logRoot_;

        // コンソールUI転送用コールバックSink
        spdlog::sink_ptr consoleSink_;

        // フレーム時間管理
        mutable std::mutex frameTimeMutex_;
        std::vector<double> frameTimeSamples_;
        size_t frameTimeSampleIndex_ = 0;

        // ログのコンストラクタ・デストラクタ
        Logger();
        ~Logger();

        // コピーコンストラクタ・代入演算子は削除
        Logger(const Logger&) = delete;
        Logger& operator=(const Logger&) = delete;

        /// @brief 古いログファイルをクリーンアップ（再帰スキャン対応）
        void CleanupOldLogFiles();

        /// @brief カテゴリ名を文字列に変換
        /// @param category ログカテゴリ
        /// @return カテゴリ名の文字列
        std::string CategoryToString(LogCategory category) const;

        /// @brief "Category/SubCategory" 形式のロガーキーを生成
        /// @param category ログカテゴリ
        /// @param subCategory サブカテゴリ
        /// @return ロガーキー文字列
        std::string BuildLoggerKey(LogCategory category, SubCategory subCategory) const;

        /// @brief ロガーを作成する（キー・ファイルパスはサブカテゴリを考慮）
        std::shared_ptr<spdlog::logger> CreateLogger(
            const std::string& loggerName,
            const std::filesystem::path& logFilePath,
            spdlog::level::level_enum defaultLevel);

        /// @brief カテゴリごとの既定ログレベルを返す
        static spdlog::level::level_enum GetDefaultCategoryLevel(LogCategory category);

        /// @brief エンジンのログレベルをspdlogのレベルへ変換する。
        static spdlog::level::level_enum ToSpdLevel(LogLevel level);
    };
}
