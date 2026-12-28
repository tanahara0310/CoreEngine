#pragma once

#include "Utility/CVar/CVar.h"

namespace CoreEngine
{
    /// @brief 雨の設定（シーンの `_environment.json` に保存する）
    namespace RainCVars
    {
        extern CVar<bool>  Enabled;
        extern CVar<float> InitialWetness;
        extern CVar<float> WetRoughness;
        extern CVar<float> WetAlbedoScale;
        extern CVar<float> TiltDegrees;
        extern CVar<int>   DebugView;
    }
}
