#pragma once
#ifdef CORE_EDITOR

#include "Graphics/Terrain/TerrainHeightfield.h"

namespace CoreEngine::TerrainHeightGenerator
{
    /// @brief 設定から高さの図を作る（ノイズは FastNoiseLite）
    TerrainHeightfield Generate(const TerrainSettings& settings);
}

#endif
