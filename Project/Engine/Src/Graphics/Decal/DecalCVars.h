#pragma once

#include "Utility/CVar/CVar.h"

namespace CoreEngine
{
    /// @brief デカールの設定
    namespace DecalCVars
    {
        extern CVar<bool> Enabled;
        extern CVar<float> DistanceScale;
        extern CVar<int> MaxSpawned;
        extern CVar<float> MinPixels;
        extern CVar<bool> DebugTiles;
    }
}
