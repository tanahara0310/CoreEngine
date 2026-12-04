#pragma once

#include "Graphics/RHI/Debug/GpuMarker.h"
#include "Graphics/RHI/Debug/GpuProfileZone.h"
#include "Graphics/RHI/Debug/GpuTimestampProfiler.h"
#include "Utility/Profiler/ProfileZone.h"

#include <cstdint>
#include <cstring>
#include <source_location>

struct ID3D12GraphicsCommandList;

namespace CoreEngine
{
    /// @brief PIX マーカーと CPU/GPU タイムスタンプと Tracy の CPU・GPU の区間を同じ範囲で積むスコープ
    /// @details 1 パスの内部を分解して計測する。名前ごとに動的スロットが割り当てられる。
    /// @note 同一スロットへ Begin/End を 1 フレームに複数回積むと最後の 1 回だけが残るため、
    ///       同じ処理を複数回走らせる場合は回ごとに別の名前を渡すこと。
    class GpuStageScope
    {
    public:
        /// @param profiler nullptr なら PIX マーカーと Tracy の区間だけを積む
        GpuStageScope(ID3D12GraphicsCommandList* cmdList,
            GpuTimestampProfiler* profiler,
            const char* name,
            GpuTimingCategory category,
            std::source_location location = std::source_location::current())
#if CORE_TRACY_ENABLED
            : cpuZone_(location.line(),
                location.file_name(), std::strlen(location.file_name()),
                location.function_name(), std::strlen(location.function_name()),
                name, std::strlen(name), static_cast<int32_t>(TRACY_CALLSTACK), true)
            , cmdList_(cmdList)
#else
            : cmdList_(cmdList)
#endif
            , profiler_(profiler)
            , gpuZone_(cmdList, name, location)
        {
            BeginGpuMarker(cmdList_, name);
            if (profiler_ && cmdList_) {
                slot_ = profiler_->GetOrCreateNamedSlot(name, category);
                if (slot_ != UINT32_MAX) {
                    profiler_->BeginCpuTimestamp(slot_);
                    profiler_->BeginGpuTimestamp(slot_, cmdList_);
                }
            }
        }

        ~GpuStageScope()
        {
            if (profiler_ && slot_ != UINT32_MAX) {
                profiler_->EndGpuTimestamp(slot_, cmdList_);
                profiler_->EndCpuTimestamp(slot_);
            }
            EndGpuMarker(cmdList_);
        }

        GpuStageScope(const GpuStageScope&) = delete;
        GpuStageScope& operator=(const GpuStageScope&) = delete;

        /// @brief CPU の区間の文へ「label=数」の 1 行を足す（記録している間だけ）
        void AddCount([[maybe_unused]] const char* label, [[maybe_unused]] uint64_t value)
        {
            CORE_PROFILE_ZONE_COUNT(cpuZone_, label, value);
        }

    private:
#if CORE_TRACY_ENABLED
        tracy::ScopedZone cpuZone_;
#endif
        ID3D12GraphicsCommandList* cmdList_ = nullptr;
        GpuTimestampProfiler* profiler_ = nullptr;
        uint32_t slot_ = UINT32_MAX;
        GpuProfileZone gpuZone_;
    };
}
