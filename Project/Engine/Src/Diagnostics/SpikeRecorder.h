#pragma once

#ifdef CORE_EDITOR

#include "Graphics/RHI/Debug/GpuTimestampProfiler.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace CoreEngine
{
    class EngineSystem;

    /// @brief 跳ねたフレームを見つけ、そのフレームの中身を Saved/Profiling/Spikes へ書き出す
    /// @details 直近のフレームの時間・パスと段ごとの時間・スクリプトの型ごとの時間を輪で持ち、
    ///          フレームの時間が直近 2 秒の中央値の Ratio 倍と MinMs を超えたフレームを、
    ///          中央値との差の大きい順に書き出す。Tracy をつないでいなくても動く。
    class SpikeRecorder
    {
    public:
        /// @brief 控えておくフレームの数
        static constexpr int kCapacity = 240;

        /// @brief 控えるスクリプトの型の数（時間の長い順）
        static constexpr int kScriptCount = 8;

        /// @param engine 統計とシーンを引くエンジン
        /// @param gpuProfiler パスと段ごとの CPU と GPU の時間
        void Initialize(EngineSystem* engine, const GpuTimestampProfiler* gpuProfiler);

        /// @brief フレームの終わりに 1 回呼ぶ（GPU の時間を読み終えた後）
        void EndFrame();

        /// @brief この起動で書き出した数
        int WrittenCount() const noexcept { return writtenCount_; }

        /// @brief 最後に書き出したファイル（無ければ空）
        const std::filesystem::path& LastFile() const noexcept { return lastFile_; }

        /// @brief 書き出す先のフォルダ
        static std::filesystem::path Directory();

    private:
        /// @brief パスか段 1 つの時間
        struct SlotTime
        {
            float cpuMs = 0.0f;
            float gpuMs = 0.0f;
        };

        /// @brief スクリプトの型 1 つの時間
        struct ScriptTime
        {
            std::array<char, 48> name{};
            float ms = 0.0f;
        };

        /// @brief 1 フレームの控え
        struct FrameRecord
        {
            uint64_t number = 0;
            double time = 0.0; ///< 控え始めてからの秒（フレームの終わり）
            std::chrono::system_clock::time_point wallTime{};
            float frameMs = 0.0f;
            float updateMs = 0.0f;
            uint32_t drawCalls = 0;
            uint32_t loadingCount = 0;
            uint64_t gpuMemoryUsed = 0;
            uint64_t gpuMemoryBudget = 0;
            bool steady = true;      ///< 跳ねたかを数えるフレームか（読み込み中などは false）
            bool hasTimings = false; ///< パスと段の時間が入ったか
            std::array<SlotTime, GpuTimestampProfiler::kSlotCount> slots{};
            uint8_t scriptCount = 0;
            std::array<ScriptTime, kScriptCount> scripts{};
        };

        /// @brief 跳ねて、書き出しを待っているフレーム
        struct PendingSpike
        {
            uint64_t number = 0;
            float medianFrameMs = 0.0f;
        };

        /// @brief 新しいフレームの控えを用意する（いちばん古い控えへ上書き）
        FrameRecord& PushRecord();

        /// @brief 番号 number のフレームの控え（無ければ nullptr）
        FrameRecord* FindRecord(uint64_t number);

        /// @brief このフレームの数・スクリプトの時間を写す
        void CaptureFrame(FrameRecord& record) const;

        /// @brief 直近の GPU の時間を、その時間のフレームの控えへ写す
        void CaptureTimings();

        /// @brief このフレームが跳ねたかを調べ、跳ねていれば書き出しを待たせる
        void DetectSpike(const FrameRecord& record);

        /// @brief 跳ねたフレームの中身を書き出す
        void WriteReport(const PendingSpike& spike);

        /// @brief record の前 2 秒の数えるフレーム（record は除く）
        std::vector<const FrameRecord*> Window(const FrameRecord& record) const;

        EngineSystem* engine_ = nullptr;
        const GpuTimestampProfiler* gpuProfiler_ = nullptr;

        std::vector<FrameRecord> records_;
        std::vector<float> frameTimes_; ///< 中央値を取るときの作業用
        int head_ = 0;
        int count_ = 0;
        uint64_t frameNumber_ = 0;

        std::chrono::steady_clock::time_point startTime_{};
        std::chrono::steady_clock::time_point lastFrameEnd_{};
        double lastSpikeTime_ = -1.0e9;

        std::optional<PendingSpike> pending_;
        int writtenCount_ = 0;
        bool limitReported_ = false;
        std::filesystem::path lastFile_;
    };
}

#endif // CORE_EDITOR
