#pragma once

#include "Graphics/RHI/Descriptor/UniqueDescriptor.h"
#include "Graphics/RHI/Resource/GpuResource.h"

#include <cstdint>

namespace CoreEngine
{
    class GraphicsCore;

    /// @brief コンピュートシェーダが読み書きする構造化バッファ（DEFAULT ヒープの実体と、UAV・SRV）
    struct GpuStructuredBuffer {
        GpuResource resource;
        UniqueDescriptor uav;
        UniqueDescriptor srv;

        /// @brief バッファとビューを作る
        /// @param stride 要素 1 つのバイト数
        /// @param elementCount 要素の数
        /// @return 作れなければ false（訳はログに残す）
        bool Create(GraphicsCore& graphics, uint32_t stride, uint32_t elementCount, const char* debugName);

        /// @brief GPU が使い終えてから返すよう預ける
        void Release(GraphicsCore& graphics);
    };
}
