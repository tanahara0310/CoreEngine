#pragma once

#include <cstdint>

#include "Math/Vector/Vector2.h"
#include "Math/Vector/Vector4.h"

namespace CoreEngine
{
    /// @brief 点の入れ物（HLSL の DDGIVolume と同じ並び）
    /// @details 段の数 cascadeCount が 0 の値は「DDGI を読まない」として読む側へ渡せる
    struct DDGIVolumeGpu {
        static constexpr uint32_t kMaxCascades = 3;

        Vector4 cascadeOriginSpacing[kMaxCascades]; // offset   0：xyz = 格子 (0,0,0) の位置 / w = 点の間隔 [m]
        Vector4 cascadeScroll[kMaxCascades];        // offset  48：xyz = 格子の巡回のずれ（整数）
        uint32_t probeCountX;                       // offset  96
        uint32_t probeCountY;                       // offset 100
        uint32_t probeCountZ;                       // offset 104
        uint32_t cascadeCount;                      // offset 108
        Vector2 irradianceTexelSize;                // offset 112：1 / 照り返しの画像の大きさ
        Vector2 distanceTexelSize;                  // offset 120：1 / 距離の画像の大きさ
        float normalBias;                           // offset 128
        float viewBias;                             // offset 132
        float intensity;                            // offset 136
        uint32_t raysPerProbe;                      // offset 140
    };
    static_assert(sizeof(DDGIVolumeGpu) == 144, "DDGIVolumeGpu と HLSL の DDGIVolume の大きさが違う");
}
