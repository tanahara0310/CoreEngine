#pragma once

#include "Utility/CVar/CVar.h"

namespace CoreEngine
{
    /// @brief 布の計算の設定
    namespace ClothCVars
    {
        extern CVar<bool> Enabled;
        extern CVar<int> SubstepRate;
        extern CVar<int> MaxSubsteps;
        extern CVar<int> MaxTriangles;
        extern CVar<bool> ClothCollision;
        extern CVar<float> HalfRateDistance;
        extern CVar<float> UpdateDistance;
        extern CVar<bool> RestOffscreen;
        extern CVar<bool> DebugDraw;
    }
}
