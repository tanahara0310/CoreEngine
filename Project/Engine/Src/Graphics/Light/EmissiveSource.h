#pragma once

#include <cstdint>

#include "Math/Vector/Vector3.h"

namespace CoreEngine
{
    /// @brief 光る物 1 つ（材質の光る色が 0 でない物）の位置・大きさ・光る色
    struct EmissiveSource {
        uint64_t id = 0;       ///< 持ち主の識別子（同じ物を見分ける）
        Vector3 center{};      ///< ワールドの境界の箱の中心
        float radius = 0.0f;   ///< 中心から境界の箱の角までの長さ [m]
        Vector3 radiance{};    ///< 光る色（物の中でいちばん明るい材質のもの）
    };
}
