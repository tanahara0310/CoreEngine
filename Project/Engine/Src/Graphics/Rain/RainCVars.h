#pragma once

#include "Utility/CVar/CVar.h"

namespace CoreEngine
{
    /// @brief 雨の設定（シーンの `_environment.json` に保存する）
    namespace RainCVars
    {
        extern CVar<bool>  Enabled;
        extern CVar<float> Amount;
        extern CVar<float> InitialWetness;
        extern CVar<float> WetRoughness;
        extern CVar<float> WetAlbedoScale;
        extern CVar<float> InitialPuddles;
        extern CVar<float> PuddleAmount;
        extern CVar<float> PuddleSize;
        extern CVar<float> PuddleRoughness;
        extern CVar<float> TimeScale;
        extern CVar<float> TiltDegrees;
        extern CVar<int>   MaxDrops;
        extern CVar<int>   MaxSplashes;
        extern CVar<int>   DebugView;
    }
}
