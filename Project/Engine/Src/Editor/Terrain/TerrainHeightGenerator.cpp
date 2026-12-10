#include "pch.h"
#ifdef CORE_EDITOR
#include "TerrainHeightGenerator.h"

#include "externals/FastNoiseLite/FastNoiseLite.h"

#include <algorithm>
#include <cmath>
#include <execution>
#include <numeric>

namespace CoreEngine::TerrainHeightGenerator
{
    TerrainHeightfield Generate(const TerrainSettings& source)
    {
        const TerrainSettings settings = source.Clamped();

        FastNoiseLite noise(settings.seed);
        noise.SetNoiseType(static_cast<FastNoiseLite::NoiseType>(settings.noiseType));
        noise.SetFractalType(static_cast<FastNoiseLite::FractalType>(settings.fractalType));
        noise.SetFrequency(1.0f / settings.noiseScale);
        noise.SetFractalOctaves(settings.octaves);
        noise.SetFractalLacunarity(settings.lacunarity);
        noise.SetFractalGain(settings.gain);

        TerrainHeightfield field;
        field.resolution = static_cast<uint32_t>(settings.resolution);
        field.spacing = settings.spacing;
        field.minHeight = settings.minHeight;
        field.heightRange = settings.heightRange;
        field.heights.resize(static_cast<size_t>(field.resolution) * field.resolution);

        // 行ごとに並列に求める（FastNoiseLite の GetNoise は状態を変えない）
        std::vector<uint32_t> rows(field.resolution);
        std::iota(rows.begin(), rows.end(), 0u);
        const float toUnit = 65535.0f / settings.heightRange;
        std::for_each(std::execution::par, rows.begin(), rows.end(), [&](uint32_t z) {
            uint16_t* const row = field.heights.data() + static_cast<size_t>(z) * field.resolution;
            for (uint32_t x = 0; x < field.resolution; ++x) {
                const float wx = static_cast<float>(x) * settings.spacing;
                const float wz = static_cast<float>(z) * settings.spacing;
                const float height = settings.baseHeight + noise.GetNoise(wx, wz) * settings.amplitude;
                const float unit = std::clamp((height - settings.minHeight) * toUnit, 0.0f, 65535.0f);
                row[x] = static_cast<uint16_t>(std::lround(unit));
            }
        });
        return field;
    }
}

#endif
