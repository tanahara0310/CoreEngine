#pragma once

#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector3.h"
#include "Math/Vector/Vector4.h"

#include <cstdint>

namespace CoreEngine
{
    /// @brief 種類 1 つ（Scatter/ScatterCommon.hlsli の ScatterTypeGpu）
    struct ScatterTypeGpu
    {
        uint32_t firstDrawable = 0;
        uint32_t drawableCount = 0;
        float drawDistance = 0.0f;
        float minCoverage = 0.0f;
        float lod1Coverage = 0.0f;
        float lod2Coverage = 0.0f;
        uint32_t pad0 = 0;
        uint32_t pad1 = 0;
    };
    static_assert(sizeof(ScatterTypeGpu) == 32);

    /// @brief 描くモデル 1 つ（ScatterDrawableGpu）
    struct ScatterDrawableGpu
    {
        Vector3 boundsCenter{};
        float boundsRadius = 0.0f;
        uint32_t firstBucket = 0;
        uint32_t lodCount = 1;
        uint32_t pad0 = 0;
        uint32_t pad1 = 0;
    };
    static_assert(sizeof(ScatterDrawableGpu) == 32);

    /// @brief 間接描画 1 回（ScatterCommandGpu）
    struct ScatterCommandGpu
    {
        uint32_t bucket = 0;
        uint32_t indexCount = 0;
        uint32_t startIndex = 0;
        uint32_t pad = 0;
    };
    static_assert(sizeof(ScatterCommandGpu) == 16);

    /// @brief 間接描画の引数 1 回分（行列のルート SRV＋DrawIndexedInstanced。ScatterIndirectArgs）
    struct ScatterIndirectArgs
    {
        uint64_t matrixAddress = 0;
        uint32_t indexCountPerInstance = 0;
        uint32_t instanceCount = 0;
        uint32_t startIndexLocation = 0;
        int32_t baseVertexLocation = 0;
        uint32_t startInstanceLocation = 0;
        uint32_t pad = 0;
    };
    static_assert(sizeof(ScatterIndirectArgs) == 32);

    /// @brief CS の定数（cbuffer ScatterParams）
    struct ScatterParamsGpu
    {
        Matrix4x4 viewProjection{};
        Matrix4x4 prevViewProjection{};
        Vector4 frustumPlanes[6]{};
        Vector3 cameraPosition{};
        float projectionScale = 1.0f;
        int32_t forcedLod = -1;
        uint32_t frustumCulling = 1;
        uint32_t instanceCount = 0;
        uint32_t bucketCount = 0;
        uint32_t commandCount = 0;
        uint32_t capacity = 0;
        uint32_t matrixAddressLow = 0;
        uint32_t matrixAddressHigh = 0;
    };
    static_assert(sizeof(ScatterParamsGpu) == 272);
}
