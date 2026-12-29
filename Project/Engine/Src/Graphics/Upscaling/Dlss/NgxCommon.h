#pragma once

/// @file NgxCommon.h
/// @brief NVIDIA の NGX（DLSS の共通の土台）の SDK を読み込む。Dlss フォルダの .cpp だけが使う
/// @details SDK（Externals/DLSS）の無いビルドでは CORE_HAS_DLSS・CORE_HAS_DLSS_RR が 0 になる

#if __has_include("DLSS/include/nvsdk_ngx.h")
#define CORE_HAS_DLSS 1
#if __has_include("DLSS/include/nvsdk_ngx_helpers_dlssd_d3d.h")
#define CORE_HAS_DLSS_RR 1
#else
#define CORE_HAS_DLSS_RR 0
#endif
#pragma warning(push, 0)
#include "DLSS/include/nvsdk_ngx.h"
#include "DLSS/include/nvsdk_ngx_defs.h"
#include "DLSS/include/nvsdk_ngx_helpers.h"
#include "DLSS/include/nvsdk_ngx_params.h"
#if CORE_HAS_DLSS_RR
#include "DLSS/include/nvsdk_ngx_helpers_dlssd_d3d.h"
#endif
#pragma warning(pop)
#else
#define CORE_HAS_DLSS 0
#define CORE_HAS_DLSS_RR 0
#endif

#if CORE_HAS_DLSS
#include <cstdint>

namespace CoreEngine::Ngx
{
    /// @brief 広げる倍率に合う DLSS の設定を選ぶ
    inline NVSDK_NGX_PerfQuality_Value SelectQuality(uint32_t renderWidth, uint32_t outputWidth)
    {
        const float ratio = static_cast<float>(outputWidth) / static_cast<float>(renderWidth);
        if (ratio < 1.05f) {
            return NVSDK_NGX_PerfQuality_Value_DLAA;
        }
        if (ratio < 1.6f) {
            return NVSDK_NGX_PerfQuality_Value_MaxQuality;
        }
        return ratio < 1.85f ? NVSDK_NGX_PerfQuality_Value_Balanced : NVSDK_NGX_PerfQuality_Value_MaxPerf;
    }
}
#endif
