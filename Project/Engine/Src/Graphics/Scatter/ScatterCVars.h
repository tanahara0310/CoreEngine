#pragma once

#include "Utility/CVar/CVar.h"

namespace CoreEngine
{
    /// @brief 大量配置の描画の設定
    namespace ScatterCVars
    {
        extern CVar<bool> Enabled;
        extern CVar<int>  MaxVisible;
        extern CVar<float> DistanceScale;
        extern CVar<float> RayTracingDistance;
        extern CVar<bool> ClearGrass;
    }
}
