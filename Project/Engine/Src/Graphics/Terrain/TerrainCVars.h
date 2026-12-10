#pragma once

#include "Utility/CVar/CVar.h"

namespace CoreEngine
{
    /// @brief 地形の描画と区画のモデルの設定
    namespace TerrainCVars
    {
        extern CVar<float> ProxyError;
        extern CVar<bool>  DebugLevels;
        extern CVar<bool>  SurfacePhoto;
        extern CVar<float> SurfaceNearDistance;
        extern CVar<bool>  SurfaceHexTiling;
        extern CVar<bool>  SurfaceMacro;
        extern CVar<bool>  SurfaceCliff;
        extern CVar<bool>  SurfaceHeightBlend;
        extern CVar<bool>  Grass;
        extern CVar<float> GrassDistance;
        extern CVar<int>   GrassLevels;
        extern CVar<bool>  GrassTranslucency;
        extern CVar<float> GrassPushRadius;
        extern CVar<bool>  GrassViewWiden;
    }
}
