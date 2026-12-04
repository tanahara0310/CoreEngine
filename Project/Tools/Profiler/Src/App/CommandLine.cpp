#include "App/CommandLine.h"

#include "Capture/CaptureSession.h"
#include "Capture/CompareData.h"
#include "Capture/EventTrack.h"
#include "Capture/FrameSnapshot.h"
#include "Capture/PlotTrack.h"
#include "Capture/RangeAnalysis.h"
#include "Capture/RecordInfo.h"
#include "Capture/ReportWriter.h"
#include "Capture/SourceInfoCache.h"
#include "Capture/ZoneStats.h"
#include "Text/TextFormat.h"
#include "TracyWorker.hpp"
#include "../public/common/TracyProtocol.hpp"

#include <Windows.h>

#include <atomic>
#include <charconv>
#include <chrono>
#include <format>
#include <optional>
#include <string_view>
#include <thread>

namespace CoreEngine::Profiler::CommandLine
{
    namespace
    {
        enum ExitCode : int
        {
            kSuccess = 0,
            kBadArguments = 1,
            kOpenFailed = 2,
            kWriteFailed = 3,
            kCancelled = 4,
        };

        constexpr const wchar_t* kReport = L"--report";
        constexpr const wchar_t* kCapture = L"--capture";
        constexpr const wchar_t* kCompare = L"--compare";

        std::atomic<bool> g_stopRequested = false;

        BOOL WINAPI OnConsoleControl(DWORD type)
        {
            if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
                g_stopRequested.store(true);
                return TRUE;
            }
            return FALSE;
        }

        /// @brief 文字の出し先（向け先のファイルか、呼んだ端末）
        class Console
        {
        public:
            Console()
            {
                handle_ = ::GetStdHandle(STD_OUTPUT_HANDLE);
                const DWORD type = (handle_ && handle_ != INVALID_HANDLE_VALUE) ? ::GetFileType(handle_) : FILE_TYPE_UNKNOWN;
                if (type == FILE_TYPE_DISK || type == FILE_TYPE_PIPE) {
                    redirected_ = true;
                    return;
                }
                handle_ = nullptr;
                if (::AttachConsole(ATTACH_PARENT_PROCESS)) {
                    const HANDLE output = ::CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        nullptr, OPEN_EXISTING, 0, nullptr);
                    if (output != INVALID_HANDLE_VALUE) {
                        handle_ = output;
                        attached_ = true;
                        // 呼んだ端末のプロンプトの後ろへ続けて書かないよう、行を改めてから書き始める
                        Write("\n");
                    }
                }
            }

            ~Console()
            {
                if (attached_) {
                    ::CloseHandle(handle_);
                }
            }

            Console(const Console&) = delete;
            Console& operator=(const Console&) = delete;

            void Write(std::string_view text)
            {
                DWORD written = 0;
                if (redirected_) {
                    ::WriteFile(handle_, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
                } else if (attached_) {
                    const std::wstring wide = Text::ToWide(text);
                    ::WriteConsoleW(handle_, wide.data(), static_cast<DWORD>(wide.size()), &written, nullptr);
                }
            }

            void Line(std::string_view text)
            {
                Write(text);
                Write("\n");
            }

        private:
            HANDLE handle_ = nullptr;
            bool redirected_ = false;
            bool attached_ = false;
        };

        /// @brief 読んだ引数
        struct Options
        {
            enum class Command
            {
                Report,
                Capture,
                Compare,
            };

            Command command = Command::Report;
            std::string input;                 ///< --report の記録
            std::vector<std::string> compared; ///< --compare の前と後の記録
            double captureSeconds = 0.0;
            std::string out;                   ///< --out
            std::string reportOut;             ///< --capture と一緒の --report
            RangeSpec range;
            bool whole = false;                ///< --whole（記録の全部を範囲にする）
            bool frameImages = false;          ///< --frame-images（受け取る間、画面写真を撮らせる）
            std::string address = "127.0.0.1";
            int port = 8086;
        };

        /// @brief 「75」「75s」「1.5s」「2m」を秒にする。読めなければ空
        std::optional<double> ParseSeconds(std::string_view text)
        {
            double scale = 1.0;
            if (text.ends_with("ms")) {
                text.remove_suffix(2);
                scale = 0.001;
            } else if (text.ends_with('s')) {
                text.remove_suffix(1);
            } else if (text.ends_with('m')) {
                text.remove_suffix(1);
                scale = 60.0;
            }
            double value = 0.0;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (error != std::errc() || end != text.data() + text.size() || value < 0.0) {
                return std::nullopt;
            }
            return value * scale;
        }

        /// @brief 引数を読む。誤りがあれば error に理由を入れて空を返す
        std::optional<Options> ParseOptions(const std::vector<std::wstring>& arguments, std::string& error)
        {
            Options options;
            bool hasCapture = false;
            bool hasCompare = false;
            for (const std::wstring& argument : arguments) {
                hasCapture = hasCapture || argument == kCapture;
                hasCompare = hasCompare || argument == kCompare;
            }
            options.command = hasCapture ? Options::Command::Capture : hasCompare ? Options::Command::Compare : Options::Command::Report;

            const auto value = [&](size_t& i, const wchar_t* name) -> std::optional<std::string> {
                if (i + 1 >= arguments.size()) {
                    error = std::format("{} の後に値がありません。", Text::ToUtf8(name));
                    return std::nullopt;
                }
                return Text::ToUtf8(arguments[++i]);
            };
            const auto seconds = [&](size_t& i, const wchar_t* name) -> std::optional<double> {
                const std::optional<std::string> text = value(i, name);
                if (!text) {
                    return std::nullopt;
                }
                const std::optional<double> parsed = ParseSeconds(*text);
                if (!parsed) {
                    error = std::format("{} の値「{}」を秒として読めません（例: 10s）。", Text::ToUtf8(name), *text);
                }
                return parsed;
            };

            for (size_t i = 0; i < arguments.size(); ++i) {
                const std::wstring& argument = arguments[i];
                if (argument == kReport) {
                    const std::optional<std::string> path = value(i, kReport);
                    if (!path) {
                        return std::nullopt;
                    }
                    (hasCapture ? options.reportOut : options.input) = *path;
                } else if (argument == kCapture) {
                    const std::optional<double> time = seconds(i, kCapture);
                    if (!time) {
                        return std::nullopt;
                    }
                    options.captureSeconds = *time;
                } else if (argument == kCompare) {
                    for (int k = 0; k < 2; ++k) {
                        const std::optional<std::string> path = value(i, kCompare);
                        if (!path) {
                            error = "--compare には前と後の記録を 2 つ渡します。";
                            return std::nullopt;
                        }
                        options.compared.push_back(*path);
                    }
                } else if (argument == L"--out") {
                    const std::optional<std::string> path = value(i, L"--out");
                    if (!path) {
                        return std::nullopt;
                    }
                    options.out = *path;
                } else if (argument == L"--from") {
                    const std::optional<double> time = seconds(i, L"--from");
                    if (!time) {
                        return std::nullopt;
                    }
                    options.range.fromSeconds = *time;
                } else if (argument == L"--to") {
                    const std::optional<double> time = seconds(i, L"--to");
                    if (!time) {
                        return std::nullopt;
                    }
                    options.range.toSeconds = *time;
                } else if (argument == L"--include-loading") {
                    options.range.includeLoading = true;
                } else if (argument == L"--whole") {
                    options.whole = true;
                } else if (argument == L"--frame-images") {
                    options.frameImages = true;
                } else if (argument == L"--connect") {
                    const std::optional<std::string> endpoint = value(i, L"--connect");
                    if (!endpoint) {
                        return std::nullopt;
                    }
                    const size_t colon = endpoint->rfind(':');
                    options.address = endpoint->substr(0, colon);
                    if (colon != std::string::npos) {
                        options.port = std::atoi(endpoint->c_str() + colon + 1);
                    }
                    if (options.address.empty() || options.port <= 0 || options.port > 65535) {
                        error = std::format("--connect の値「{}」を アドレス:ポート として読めません。", *endpoint);
                        return std::nullopt;
                    }
                } else {
                    error = std::format("知らない引数です: {}", Text::ToUtf8(argument));
                    return std::nullopt;
                }
            }

            // 既定は、最初の読み込みが終わった次のフレームから記録の終わりまで
            options.range.afterLoading = !options.whole;
            switch (options.command) {
            case Options::Command::Report:
                if (options.input.empty()) {
                    error = "--report には記録（.tracy）を渡します。";
                    return std::nullopt;
                }
                break;
            case Options::Command::Capture:
                if (options.captureSeconds <= 0.0) {
                    error = "--capture には受け取る秒を渡します（例: --capture 75）。";
                    return std::nullopt;
                }
                if (options.out.empty()) {
                    error = "--capture には保存先の --out 記録.tracy が要ります。";
                    return std::nullopt;
                }
                break;
            case Options::Command::Compare:
                if (options.compared.size() != 2) {
                    error = "--compare には前と後の記録を 2 つ渡します。";
                    return std::nullopt;
                }
                break;
            }
            return options;
        }

        void PrintUsage(Console& console)
        {
            console.Line("使い方:");
            console.Line("  CoreEngineProfiler.exe --report 記録.tracy [--from 10s] [--to 70s] [--whole] [--include-loading] [--out 集計.md]");
            console.Line("  CoreEngineProfiler.exe --capture 75 --out 記録.tracy [--report 集計.md] [--frame-images] [--connect 127.0.0.1:8086]");
            console.Line("  CoreEngineProfiler.exe --compare 前.tracy 後.tracy [--from 10s] [--to 70s] [--whole] [--include-loading] [--out 比較.md]");
            console.Line("範囲の既定は、最初の読み込みが終わった次のフレームから記録の終わりまで。--whole で記録の全部、--from と --to で記録の始まりからの秒。");
        }

        double SecondsSince(std::chrono::steady_clock::time_point start)
        {
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        }

        /// @brief 文を --out へ書くか、無ければ端末へ出す
        int Output(Console& console, const std::string& out, const std::string& text, const char* what)
        {
            if (out.empty()) {
                console.Write(text);
                return kSuccess;
            }
            if (!WriteTextFile(out, text)) {
                console.Line(std::format("{}を書けませんでした: {}", what, out));
                return kWriteFailed;
            }
            console.Line(std::format("{}を書き出しました: {}", what, out));
            return kSuccess;
        }

        /// @brief 開いた記録の、区間の場所ごとの統計を作り終えるまで待つ
        void WaitForStatistics(tracy::Worker& worker)
        {
            for (;;) {
                {
                    auto lock = worker.ObtainLockForMainThread();
                    if ((worker.AreSourceLocationZonesReady() && worker.AreGpuSourceLocationZonesReady()) || worker.IsBackgroundDone()) {
                        return;
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        }

        std::unique_ptr<tracy::Worker> LoadRecord(Console& console, const std::string& path)
        {
            console.Line("記録を読み込んでいます: " + path);
            const auto start = std::chrono::steady_clock::now();
            std::string error;
            std::unique_ptr<tracy::Worker> worker = LoadTraceFile(path, error);
            if (!worker) {
                console.Line(error);
                return nullptr;
            }
            WaitForStatistics(*worker);
            console.Line(std::format("読み込みました（{:.1f} 秒）", SecondsSince(start)));
            return worker;
        }

        /// @brief 受け取り役の記録の集計の Markdown
        std::string BuildReport(tracy::Worker& worker, const std::string& source, const RangeSpec& spec)
        {
            auto lock = worker.ObtainLockForMainThread();
            const tracy::Worker& record = worker;
            FrameSnapshot frames;
            EventTrack events;
            SourceInfoCache sources;
            CopyWholeRecord(record, frames, events, sources);
            const FrameFilter filter = MakeFilter(record, frames, events, spec);
            RangeAnalysis analysis;
            AnalyzeRange(record, frames, sources, events, filter, kHeavyFrameLimit, analysis);
            std::vector<ZoneStatRow> cpu;
            std::vector<ZoneStatRow> gpu;
            CountZoneStats(record, frames, filter, ZoneStatsOptions{}, cpu, gpu);
            const RecordInfo info = ReadRecordInfo(record, events, frames);
            PlotTrack plots;
            plots.Update(record);
            const PlotSummary plotSummary = SummarizePlots(plots, frames, filter);
            const std::vector<Diagnosis> diagnosis = Diagnose(analysis.summary, filter, info, plotSummary);

            ReportInput input;
            input.source = source;
            input.info = &info;
            input.rangeText = FilterRangeText(frames, filter, record.GetFirstTime());
            input.summary = &analysis.summary;
            input.plots = &plotSummary;
            input.diagnosis = &diagnosis;
            input.cpu = &cpu;
            input.gpu = &gpu;
            input.heavy = &analysis.heavy;
            return WriteReportMarkdown(input);
        }

        int RunReport(Console& console, const Options& options)
        {
            std::unique_ptr<tracy::Worker> worker = LoadRecord(console, options.input);
            if (!worker) {
                return kOpenFailed;
            }
            const std::string report = BuildReport(*worker, std::string(Text::FileName(options.input)), options.range);
            return Output(console, options.out, report, "集計");
        }

        uint64_t FrameCount(tracy::Worker& worker)
        {
            auto lock = worker.ObtainLockForMainThread();
            const tracy::FrameData* frames = worker.GetFramesBase();
            return frames ? worker.GetFrameCount(*frames) : 0;
        }

        uint64_t FrameImageCount(tracy::Worker& worker)
        {
            auto lock = worker.ObtainLockForMainThread();
            return worker.GetFrameImages().size();
        }

        /// @brief つないだ相手の Tracy のパラメータ「画面写真を撮る」が届いていれば入れる
        /// @return 入れたら true（まだ届いていなければ false）
        bool TryEnableFrameImages(Console& console, tracy::Worker& worker)
        {
            auto lock = worker.ObtainLockForMainThread();
            const std::optional<size_t> index = FindParameterIndex(worker, kFrameImageParameter);
            if (!index) {
                return false;
            }
            worker.SetParameter(*index, 1);
            console.Line("画面写真を撮ります。");
            return true;
        }

        int RunCapture(Console& console, const Options& options)
        {
            auto worker = std::make_unique<tracy::Worker>(options.address.c_str(), static_cast<uint16_t>(options.port), -1);
            console.Line(std::format("{}:{} の相手を待っています。Debug か Development のエディタを起動すると受け取り始めます（Ctrl+C でやめる）。",
                options.address, options.port));
            while (!worker->HasData()) {
                switch (static_cast<tracy::HandshakeStatus>(worker->GetHandshakeStatus())) {
                case tracy::HandshakeProtocolMismatch:
                    console.Line("相手の Tracy の版が違うのでつなげません。");
                    return kOpenFailed;
                case tracy::HandshakeNotAvailable:
                    console.Line("相手はもうほかの画面とつながっています。プロファイラーの窓などを閉じてから、もう一度走らせてください。");
                    return kOpenFailed;
                case tracy::HandshakeDropped:
                    console.Line("つなぐ途中で相手が切れました。");
                    return kOpenFailed;
                default:
                    break;
                }
                if (g_stopRequested.load()) {
                    console.Line("やめました。");
                    return kCancelled;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }

            console.Line(std::format("つながりました（{}）。{:g} 秒受け取ります。", worker->GetCaptureProgram(), options.captureSeconds));
            bool frameImagesOn = false;
            const auto start = std::chrono::steady_clock::now();
            double nextProgress = 10.0;
            for (;;) {
                const double elapsed = SecondsSince(start);
                if (options.frameImages && !frameImagesOn) {
                    frameImagesOn = TryEnableFrameImages(console, *worker);
                }
                if (elapsed >= options.captureSeconds) {
                    break;
                }
                if (!worker->IsConnected()) {
                    console.Line(std::format("{:.0f} 秒で相手が終わりました。受け取った分を保存します。", elapsed));
                    break;
                }
                if (g_stopRequested.load()) {
                    console.Line(std::format("{:.0f} 秒で止めました。受け取った分を保存します。", elapsed));
                    break;
                }
                if (elapsed >= nextProgress) {
                    console.Line(std::format("  {:.0f} / {:g} 秒（{} フレーム）", elapsed, options.captureSeconds, Text::FormatCount(FrameCount(*worker))));
                    nextProgress += 10.0;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            if (options.frameImages && !frameImagesOn) {
                console.Line("相手に「画面写真を撮る」が届きませんでした（v0.133.0 からのエディタにあります）。写真なしで受け取りました。");
            }
            worker->Disconnect();
            const auto disconnectStart = std::chrono::steady_clock::now();
            while (worker->IsConnected() && SecondsSince(disconnectStart) < 10.0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }

            if (!WriteTraceFile(*worker, options.out)) {
                console.Line("記録を保存できませんでした: " + options.out);
                return kWriteFailed;
            }
            const uint64_t images = FrameImageCount(*worker);
            console.Line(std::format("記録を保存しました: {}（{} フレーム{}）", options.out, Text::FormatCount(FrameCount(*worker)),
                images > 0 ? std::format("・写真 {} 枚", Text::FormatCount(images)) : std::string()));

            if (options.reportOut.empty()) {
                return kSuccess;
            }
            WaitForStatistics(*worker);
            const std::string report = BuildReport(*worker, std::string(Text::FileName(options.out)), options.range);
            return Output(console, options.reportOut, report, "集計");
        }

        /// @brief 記録を読み込んで比べる片方を数え、受け取り役は捨てる
        std::optional<CompareSide> LoadCompareSide(Console& console, const std::string& path, const RangeSpec& spec)
        {
            std::unique_ptr<tracy::Worker> worker = LoadRecord(console, path);
            if (!worker) {
                return std::nullopt;
            }
            auto lock = worker->ObtainLockForMainThread();
            const tracy::Worker& record = *worker;
            FrameSnapshot frames;
            EventTrack events;
            SourceInfoCache sources;
            CopyWholeRecord(record, frames, events, sources);
            const FrameFilter filter = MakeFilter(record, frames, events, spec);
            PlotTrack plots;
            plots.Update(record);
            CompareSide side;
            side.label = std::string(Text::FileName(path));
            BuildCompareSide(record, frames, sources, events, plots, filter, side);
            return side;
        }

        int RunCompare(Console& console, const Options& options)
        {
            const std::optional<CompareSide> before = LoadCompareSide(console, options.compared[0], options.range);
            if (!before) {
                return kOpenFailed;
            }
            const std::optional<CompareSide> after = LoadCompareSide(console, options.compared[1], options.range);
            if (!after) {
                return kOpenFailed;
            }
            const std::string text = WriteCompareMarkdown(*before, *after, CompareZones(*before, *after));
            return Output(console, options.out, text, "比べた結果");
        }
    }

    bool IsCommand(const std::vector<std::wstring>& arguments)
    {
        for (const std::wstring& argument : arguments) {
            if (argument == kReport || argument == kCapture || argument == kCompare) {
                return true;
            }
        }
        return false;
    }

    int Run(const std::vector<std::wstring>& arguments)
    {
        Console console;
        ::SetConsoleCtrlHandler(OnConsoleControl, TRUE);

        std::string error;
        const std::optional<Options> options = ParseOptions(arguments, error);
        if (!options) {
            console.Line(error);
            PrintUsage(console);
            return kBadArguments;
        }
        switch (options->command) {
        case Options::Command::Capture:
            return RunCapture(console, *options);
        case Options::Command::Compare:
            return RunCompare(console, *options);
        default:
            return RunReport(console, *options);
        }
    }
}
