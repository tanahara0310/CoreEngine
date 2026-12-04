#include "pch.h"
#include "Diagnostics/SpikeRecorder.h"

#ifdef CORE_EDITOR

#include "Diagnostics/EngineStats.h"
#include "EngineSystem/EngineSystem.h"
#include "EngineSystem/EngineVersion.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Scene/SceneManager.h"
#include "Script/ScriptComponentType.h"
#include "Script/ScriptHost.h"
#include "Script/ScriptSubsystem.h"
#include "Utility/CVar/CVar.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"
#include "Utility/Profiler/ProfileEvents.h"
#include "Utility/Profiler/ProfileZone.h"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <format>
#include <fstream>

namespace CoreEngine
{
    namespace
    {
        CVar<bool> cvSpikeEnabled{
            "d.Spike.Enabled", true,
            "跳ねたフレームの中身を Saved/Profiling/Spikes へ書き出す（エディタだけ）" };

        CVar<float> cvSpikeRatio{
            "d.Spike.Ratio", 2.0f,
            "フレームの時間が直近 2 秒の中央値の何倍を超えたら跳ねたと見なすか",
            CVarRange{ 1.2f, 10.0f } };

        CVar<float> cvSpikeMinMs{
            "d.Spike.MinMs", 33.3f,
            "これより短いフレームは跳ねたと見なさない（ms）",
            CVarRange{ 5.0f, 1000.0f } };

        CVar<int> cvSpikeMaxPerRun{
            "d.Spike.MaxPerRun", 50,
            "1 回の起動で書き出す数の上限",
            CVarRange{ 1.0f, 1000.0f } };

        /// 中央値を取る長さ（秒）
        constexpr double kWindowSeconds = 2.0;

        /// 跳ねたかを調べ始めるのに要る、数えるフレームの数
        constexpr size_t kMinWindowFrames = 30;

        /// 跳ねたと見なしてから次に見なすまでの間（秒）
        constexpr double kMinSpikeInterval = 1.0;

        /// 跳ねたフレームから書き出すまでのフレーム数（GPU の時間が届くのを待つ）
        constexpr uint64_t kWriteDelayFrames = 3;

        /// 「いつもより増えた所」に出す数と、出す差の下限（ms）
        constexpr size_t kMaxIncreaseLines = 10;
        constexpr float kMinIncreaseMs = 0.2f;

        /// 出来事とログを拾う前後の長さ
        constexpr auto kEventMargin = std::chrono::seconds(1);

        /// フレームの時間の並びを 1 つにまとめる数
        constexpr int kTimelineGroup = 10;

        /// @brief values の中央値（values は並べ替える。空なら 0）
        float Median(std::vector<float>& values)
        {
            if (values.empty()) {
                return 0.0f;
            }
            const size_t mid = values.size() / 2;
            std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(mid), values.end());
            return values[mid];
        }

        /// @brief 時刻を「2026-11-28 13:05:21」の形にする（diskName なら「20261128_130521」）
        std::string FormatTime(std::chrono::system_clock::time_point time, bool diskName)
        {
            const std::time_t seconds = std::chrono::system_clock::to_time_t(time);
            std::tm local{};
            localtime_s(&local, &seconds);
            return diskName
                ? std::format("{:04}{:02}{:02}_{:02}{:02}{:02}", local.tm_year + 1900, local.tm_mon + 1,
                    local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec)
                : std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}", local.tm_year + 1900, local.tm_mon + 1,
                    local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec);
        }

        /// @brief 「いつもより増えた所」の 1 行
        struct Increase
        {
            const char* side = "";
            std::string name;
            float value = 0.0f;
            float median = 0.0f;
        };

        /// @brief 「（描画の記録 61.0 ms・いつも 5.7）」の形
        std::string ValueAndUsual(const char* label, float value, float usual)
        {
            return std::format("{} {:.1f} ms・いつも {:.1f}", label, value, usual);
        }
    }

    void SpikeRecorder::Initialize(EngineSystem* engine, const GpuTimestampProfiler* gpuProfiler)
    {
        engine_ = engine;
        gpuProfiler_ = gpuProfiler;
        records_.assign(static_cast<size_t>(kCapacity), FrameRecord{});
        frameTimes_.reserve(static_cast<size_t>(kCapacity));
        head_ = 0;
        count_ = 0;
        startTime_ = std::chrono::steady_clock::now();
        lastFrameEnd_ = startTime_;
    }

    std::filesystem::path SpikeRecorder::Directory()
    {
        return ProjectPaths::Resolve("Application/Saved/Profiling/Spikes");
    }

    void SpikeRecorder::EndFrame()
    {
        if (records_.empty()) {
            return;
        }

        const auto now = std::chrono::steady_clock::now();
        const bool unsteady = ProfileEvents::ConsumeUnsteadyFrame();

        FrameRecord& record = PushRecord();
        record.number = ++frameNumber_;
        record.time = std::chrono::duration<double>(now - startTime_).count();
        record.wallTime = std::chrono::system_clock::now();
        record.frameMs = std::chrono::duration<float, std::milli>(now - lastFrameEnd_).count();
        lastFrameEnd_ = now;

        const SceneManager* const sceneManager = engine_ ? engine_->GetSceneManager() : nullptr;
        const bool loading = sceneManager && !sceneManager->CanLoadSceneNow();
        record.steady = !unsteady && !loading && frameNumber_ > 1;

        CaptureFrame(record);
        CaptureTimings();

        if (cvSpikeEnabled.Get()) {
            if (pending_ && frameNumber_ >= pending_->number + kWriteDelayFrames) {
                const PendingSpike spike = *pending_;
                pending_.reset();
                WriteReport(spike);
            }
            if (!pending_) {
                DetectSpike(record);
            }
        } else {
            pending_.reset();
        }
    }

    SpikeRecorder::FrameRecord& SpikeRecorder::PushRecord()
    {
        FrameRecord& record = records_[static_cast<size_t>(head_)];
        head_ = (head_ + 1) % kCapacity;
        count_ = (std::min)(count_ + 1, kCapacity);
        record.hasTimings = false;
        record.scriptCount = 0;
        return record;
    }

    SpikeRecorder::FrameRecord* SpikeRecorder::FindRecord(uint64_t number)
    {
        for (int i = 1; i <= count_; ++i) {
            FrameRecord& record = records_[static_cast<size_t>((head_ - i + kCapacity) % kCapacity)];
            if (record.number == number) {
                return &record;
            }
            if (record.number < number) {
                break;
            }
        }
        return nullptr;
    }

    void SpikeRecorder::CaptureFrame(FrameRecord& record) const
    {
        const EngineStats& stats = EngineStats::GetInstance();
        record.updateMs = stats.GetFrameTimings().updateMs;
        record.drawCalls = stats.GetRenderStats().drawCallCount + stats.GetRenderStats().instancedDrawCallCount;
        record.loadingCount = stats.GetResourceCacheStats().loadingResourceCount;
        record.gpuMemoryUsed = stats.GetMemoryStats().gpuMemoryUsageBytes;
        record.gpuMemoryBudget = stats.GetMemoryStats().gpuMemoryBudgetBytes;

        ScriptSubsystem* const script = engine_ ? engine_->GetSubsystem<ScriptSubsystem>() : nullptr;
        const ScriptHost* const host = script ? script->GetHost() : nullptr;
        if (!host) {
            return;
        }
        for (const auto& type : host->GetTypes()) {
            const float ms = static_cast<float>(type->GetLastFrameCostMs());
            if (ms <= 0.0f) {
                continue;
            }
            int slot = record.scriptCount;
            if (slot >= kScriptCount) {
                const auto shortest = std::min_element(record.scripts.begin(), record.scripts.end(),
                    [](const ScriptTime& a, const ScriptTime& b) { return a.ms < b.ms; });
                if (shortest->ms >= ms) {
                    continue;
                }
                slot = static_cast<int>(shortest - record.scripts.begin());
            } else {
                ++record.scriptCount;
            }
            ScriptTime& entry = record.scripts[static_cast<size_t>(slot)];
            const std::string& name = type->GetName();
            const size_t length = (std::min)(name.size(), entry.name.size() - 1);
            std::memcpy(entry.name.data(), name.data(), length);
            entry.name[length] = '\0';
            entry.ms = ms;
        }
    }

    void SpikeRecorder::CaptureTimings()
    {
        if (!gpuProfiler_ || !gpuProfiler_->IsInitialized() || !engine_) {
            return;
        }
        GraphicsCore* const graphics = engine_->GetService<GraphicsCore>();
        if (!graphics) {
            return;
        }
        // 読んだ GPU の時間は、コマの枠の数から 1 引いたフレームだけ前のもの
        const uint64_t lag = graphics->Frame().FramesInFlight() > 0 ? graphics->Frame().FramesInFlight() - 1 : 0;
        if (frameNumber_ <= lag) {
            return;
        }
        FrameRecord* const target = FindRecord(frameNumber_ - lag);
        if (!target) {
            return;
        }
        const auto& results = gpuProfiler_->GetResults();
        for (size_t i = 0; i < results.size(); ++i) {
            target->slots[i].cpuMs = results[i].cpuMs;
            target->slots[i].gpuMs = results[i].gpuMs;
        }
        target->hasTimings = true;
    }

    std::vector<const SpikeRecorder::FrameRecord*> SpikeRecorder::Window(const FrameRecord& record) const
    {
        std::vector<const FrameRecord*> window;
        window.reserve(static_cast<size_t>(count_));
        for (int i = 0; i < count_; ++i) {
            const FrameRecord& other = records_[static_cast<size_t>((head_ - count_ + i + kCapacity) % kCapacity)];
            if (other.number == record.number || !other.steady) {
                continue;
            }
            if (other.time < record.time && other.time >= record.time - kWindowSeconds) {
                window.push_back(&other);
            }
        }
        return window;
    }

    void SpikeRecorder::DetectSpike(const FrameRecord& record)
    {
        if (!record.steady) {
            return;
        }
        frameTimes_.clear();
        for (int i = 0; i < count_; ++i) {
            const FrameRecord& other = records_[static_cast<size_t>((head_ - count_ + i + kCapacity) % kCapacity)];
            if (other.number != record.number && other.steady
                && other.time < record.time && other.time >= record.time - kWindowSeconds) {
                frameTimes_.push_back(other.frameMs);
            }
        }
        if (frameTimes_.size() < kMinWindowFrames) {
            return;
        }
        const float median = Median(frameTimes_);
        if (record.frameMs <= median * cvSpikeRatio.Get() || record.frameMs <= cvSpikeMinMs.Get()) {
            return;
        }
        if (record.time - lastSpikeTime_ < kMinSpikeInterval) {
            return;
        }
        if (writtenCount_ >= cvSpikeMaxPerRun.Get()) {
            if (!limitReported_) {
                limitReported_ = true;
                Logger::GetInstance().Logf(LogLevel::Info, LogCategory::System,
                    "引っかかりの書き出しが上限（{} 件）に来たので、この起動ではもう書き出しません", writtenCount_);
            }
            return;
        }
        lastSpikeTime_ = record.time;
        pending_ = PendingSpike{ record.number, median };
        CORE_PROFILE_EVENT("引っかかり", std::format("{:.1f} ms（いつも {:.1f} ms）", record.frameMs, median));
    }

    void SpikeRecorder::WriteReport(const PendingSpike& spike)
    {
        CORE_PROFILE_ZONE("SpikeRecorder::WriteReport");
        const FrameRecord* const record = FindRecord(spike.number);
        if (!record) {
            return;
        }
        const std::vector<const FrameRecord*> window = Window(*record);

        // 直近 2 秒の中央値
        std::vector<float> values;
        values.reserve(window.size());
        const auto medianOf = [&](auto&& get, bool needsTimings) {
            values.clear();
            for (const FrameRecord* other : window) {
                if (!needsTimings || other->hasTimings) {
                    values.push_back(get(*other));
                }
            }
            return Median(values);
        };

        const uint32_t totalSlot = static_cast<uint32_t>(GpuTimestampSlot::Total);
        const float medianUpdate = medianOf([](const FrameRecord& r) { return r.updateMs; }, false);
        const float medianRender = medianOf([&](const FrameRecord& r) { return r.slots[totalSlot].cpuMs; }, true);
        const float medianGpu = medianOf([&](const FrameRecord& r) { return r.slots[totalSlot].gpuMs; }, true);

        std::string text;
        text += std::format("引っかかり：フレーム {:.1f} ms（いつもは {:.1f} ms）  {}  フレーム {}\n",
            record->frameMs, spike.medianFrameMs, FormatTime(record->wallTime, false), record->number);

        // CPU と GPU のどちらで止まったか
        if (record->hasTimings) {
            const float render = record->slots[totalSlot].cpuMs;
            const float gpu = record->slots[totalSlot].gpuMs;
            const float excess = record->frameMs - spike.medianFrameMs;
            const float cpuExcess = (record->updateMs - medianUpdate) + (render - medianRender);
            const float gpuExcess = gpu - medianGpu;
            const char* verdict = "どちらとも言えません（記録していない所で止まっています）";
            if (gpuExcess > cpuExcess && gpuExcess >= excess * 0.5f) {
                verdict = "GPU 側で止まっています";
            } else if (cpuExcess >= excess * 0.5f) {
                verdict = "CPU 側で止まっています";
            }
            text += std::format("CPU と GPU：{}（{} / {} / {}）\n", verdict,
                ValueAndUsual("更新", record->updateMs, medianUpdate),
                ValueAndUsual("描画の記録", render, medianRender),
                ValueAndUsual("GPU", gpu, medianGpu));
        } else {
            text += std::format("CPU と GPU：パスごとの時間が取れませんでした（{}）\n",
                ValueAndUsual("更新", record->updateMs, medianUpdate));
        }

        // いつもより増えた所
        std::vector<Increase> increases;
        increases.push_back({ "CPU", "更新（Update）", record->updateMs, medianUpdate });
        if (record->hasTimings && gpuProfiler_) {
            for (uint32_t slot = 0; slot < GpuTimestampProfiler::kSlotCount; ++slot) {
                if (slot == totalSlot) {
                    continue;
                }
                const char* const name = gpuProfiler_->GetSlotName(slot);
                if (!name || !*name) {
                    continue;
                }
                const SlotTime& value = record->slots[slot];
                increases.push_back({ "CPU", name, value.cpuMs,
                    medianOf([slot](const FrameRecord& r) { return r.slots[slot].cpuMs; }, true) });
                increases.push_back({ "GPU", name, value.gpuMs,
                    medianOf([slot](const FrameRecord& r) { return r.slots[slot].gpuMs; }, true) });
            }
        }
        for (uint8_t i = 0; i < record->scriptCount; ++i) {
            const ScriptTime& script = record->scripts[i];
            const std::string_view name(script.name.data());
            const float usual = medianOf([name](const FrameRecord& r) {
                for (uint8_t j = 0; j < r.scriptCount; ++j) {
                    if (name == r.scripts[j].name.data()) {
                        return r.scripts[j].ms;
                    }
                }
                return 0.0f;
            }, false);
            increases.push_back({ "スクリプト", std::string(name), script.ms, usual });
        }
        std::erase_if(increases, [](const Increase& item) { return item.value - item.median < kMinIncreaseMs; });
        std::stable_sort(increases.begin(), increases.end(), [](const Increase& a, const Increase& b) {
            return (a.value - a.median) > (b.value - b.median);
        });
        if (increases.size() > kMaxIncreaseLines) {
            increases.resize(kMaxIncreaseLines);
        }
        text += "いつもより増えた所（直近 2 秒の中央値との差の大きい順）\n";
        if (increases.empty()) {
            text += "  なし（パスとスクリプトの記録には目立って増えた所がありません）\n";
        }
        for (const Increase& item : increases) {
            text += std::format("  {:<10} {:<32} +{:.1f} ms（{:.1f} / いつも {:.1f}）\n",
                item.side, item.name, item.value - item.median, item.value, item.median);
        }

        // 前後 1 秒の出来事と警告・エラー
        const std::vector<ProfileEvents::Entry> entries =
            ProfileEvents::Between(record->wallTime - kEventMargin, record->wallTime + kEventMargin);
        const auto writeEntries = [&](bool events) {
            bool any = false;
            for (const ProfileEvents::Entry& entry : entries) {
                const bool isEvent = entry.kind == ProfileEvents::Kind::Event;
                if (isEvent != events) {
                    continue;
                }
                any = true;
                const double offset = std::chrono::duration<double>(entry.time - record->wallTime).count();
                const char* const prefix = isEvent ? "" : (entry.kind == ProfileEvents::Kind::Error ? "エラー  " : "警告  ");
                text += std::format("  {:+.2f} s  {}{}\n", offset, prefix, entry.text);
            }
            if (!any) {
                text += "  なし\n";
            }
        };
        text += "出来事（前後 1 秒）\n";
        writeEntries(true);
        text += "ログ（前後 1 秒の警告とエラー）\n";
        writeEntries(false);

        // 直前 2 秒のフレームの時間
        text += std::format("直前 2 秒のフレームの時間（{} フレームごとの最大・ms）\n ", kTimelineGroup);
        {
            float groupMax = 0.0f;
            int inGroup = 0;
            for (int i = 0; i < count_; ++i) {
                const FrameRecord& other = records_[static_cast<size_t>((head_ - count_ + i + kCapacity) % kCapacity)];
                if (other.time < record->time - kWindowSeconds || other.number > record->number) {
                    continue;
                }
                groupMax = (std::max)(groupMax, other.frameMs);
                if (++inGroup == kTimelineGroup || other.number == record->number) {
                    text += std::format(" {:.0f}", groupMax);
                    groupMax = 0.0f;
                    inGroup = 0;
                }
            }
            text += "\n";
        }

        // 数と記録の情報
        text += std::format("描画 {} 回（モデル）・読み込み中 {}", record->drawCalls, record->loadingCount);
        if (record->gpuMemoryBudget > 0) {
            constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
            text += std::format("・GPU メモリ {:.1f} / {:.1f} GB",
                static_cast<double>(record->gpuMemoryUsed) / kGiB, static_cast<double>(record->gpuMemoryBudget) / kGiB);
        }
        text += "\n";

#if defined(_DEBUG)
        constexpr const char* kConfiguration = "Debug";
#else
        constexpr const char* kConfiguration = "Development";
#endif
        const SceneManager* const sceneManager = engine_ ? engine_->GetSceneManager() : nullptr;
        const GraphicsCore* const graphics = engine_ ? engine_->GetService<GraphicsCore>() : nullptr;
        text += std::format("版 {} {}・シーン {}・{}×{}\n", kEngineVersion, kConfiguration,
            sceneManager ? sceneManager->GetCurrentSceneName() : std::string("-"),
            graphics ? graphics->GetClientWidth() : 0, graphics ? graphics->GetClientHeight() : 0);

        // 書き出す
        std::error_code ec;
        const std::filesystem::path directory = Directory();
        std::filesystem::create_directories(directory, ec);
        const std::filesystem::path file = directory /
            std::format("Spike_{}_f{}.txt", FormatTime(record->wallTime, true), record->number);
        std::ofstream stream(file, std::ios::binary | std::ios::trunc);
        if (!stream) {
            Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::System,
                "引っかかりの記録を書けませんでした: {}", Logger::GetInstance().PathToUtf8(file));
            return;
        }
        stream.write(text.data(), static_cast<std::streamsize>(text.size()));
        stream.close();

        ++writtenCount_;
        lastFile_ = file;
        Logger::GetInstance().Logf(LogLevel::Info, LogCategory::System,
            "引っかかり {:.1f}ms（いつも {:.1f}ms）→ Saved/Profiling/Spikes/{}",
            record->frameMs, spike.medianFrameMs, Logger::GetInstance().PathToUtf8(file.filename()));
    }
}

#endif // CORE_EDITOR
