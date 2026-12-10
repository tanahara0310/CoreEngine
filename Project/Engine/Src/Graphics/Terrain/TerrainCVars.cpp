#include "pch.h"
#include "TerrainCVars.h"

namespace CoreEngine
{
    namespace TerrainCVars
    {
        CVar<float> ProxyError{ "r.Terrain.ProxyError", 0.02f,
            "区画のモデル（影・水の映り込み・当たりに使う形）が、高さの図からずれてよい上限 [m]。変えたら地形を作り直すと効く",
            CVarRange{ 0.001f, 1.0f } };
        CVar<bool> DebugLevels{ "r.Terrain.DebugLevels", false,
            "地形を、カメラを囲む格子の段ごとの色で塗る" };
    }
}
