#include "pch.h"
#ifdef CORE_EDITOR
#include "TerrainSurfaceBaker.h"

#include "Math/ColorSpace.h"
#include "Math/MathCore.h"
#include "Utility/Logger/Logger.h"
#include "Utility/Path/ProjectPaths.h"

#include "externals/DirectXTex/DirectXTex.h"
#include "externals/FastNoiseLite/FastNoiseLite.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <execution>
#include <numeric>

namespace CoreEngine::TerrainSurfaceBaker
{
    namespace
    {
        constexpr float kRadiansToDegrees = 57.29577951f;

        /// @brief 凹みで暗くする深さ [m]（この深さでいちばん暗い）
        constexpr float kConcavityDarkDepth = 3.0f;

        /// @brief 凹みで暗くする割合の上限
        constexpr float kConcavityDarkness = 0.35f;

        /// @brief 材質の枠が足りないときの色（リニアの灰色）
        constexpr float kFallbackGray = 0.214f;

        /// @brief まだらのノイズを付けた規則
        struct PreparedRule
        {
            TerrainSurfaceRule rule;
            FastNoiseLite noise;
        };

        uint32_t PackColor(const Vector3& linear, float occlusion)
        {
            const Vector3 srgb = ColorSpace::LinearToSrgb(linear);
            const auto byte = [](float value) {
                return static_cast<uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
            };
            return byte(srgb.x) | (byte(srgb.y) << 8) | (byte(srgb.z) << 16) | (byte(occlusion) << 24);
        }
    }

    Vector3 ComputeImageAverage(const std::string& path)
    {
        const Vector3 white{ 1.0f, 1.0f, 1.0f };
        if (path.empty()) {
            return white;
        }
        DirectX::ScratchImage loaded;
        if (FAILED(DirectX::LoadFromWICFile(ProjectPaths::Resolve(path).c_str(), DirectX::WIC_FLAGS_DEFAULT_SRGB,
                nullptr, loaded))) {
            Logger::GetInstance().Warnf(LogCategory::System, "Terrain: 材質の色の画像を読めません: {}", path);
            return white;
        }
        // sRGB の形式から浮動小数へ変えると、リニアの値になる
        DirectX::ScratchImage converted;
        if (FAILED(DirectX::Convert(*loaded.GetImage(0, 0, 0), DXGI_FORMAT_R32G32B32A32_FLOAT, DirectX::TEX_FILTER_DEFAULT,
                DirectX::TEX_THRESHOLD_DEFAULT, converted))) {
            return white;
        }
        const DirectX::Image& image = *converted.GetImage(0, 0, 0);
        double sum[3] = { 0.0, 0.0, 0.0 };
        for (size_t row = 0; row < image.height; ++row) {
            const auto* const pixels = reinterpret_cast<const float*>(image.pixels + row * image.rowPitch);
            for (size_t x = 0; x < image.width; ++x) {
                sum[0] += pixels[x * 4 + 0];
                sum[1] += pixels[x * 4 + 1];
                sum[2] += pixels[x * 4 + 2];
            }
        }
        const double count = static_cast<double>((std::max)(image.width * image.height, size_t{ 1 }));
        return Vector3{ static_cast<float>(sum[0] / count), static_cast<float>(sum[1] / count),
            static_cast<float>(sum[2] / count) };
    }

    void Bake(const TerrainHeightfield& field, const TerrainSettings& source, const std::vector<Vector3>& averageColors,
              TerrainSurfaceMaps& maps, const Rect& rect)
    {
        if (!field.IsValid()) {
            return;
        }
        const auto started = std::chrono::steady_clock::now();
        const TerrainSettings settings = source.Clamped();
        const uint32_t resolution = field.resolution;
        Rect area = rect;
        if (maps.resolution != resolution || !maps.IsValid()) {
            maps.Resize(resolution);
            area = Rect{};
        }
        area.x1 = (std::min)(area.x1, resolution - 1);
        area.z1 = (std::min)(area.z1, resolution - 1);
        if (area.x0 > area.x1 || area.z0 > area.z1) {
            return;
        }
        const int32_t last = static_cast<int32_t>(resolution) - 1;
        const uint32_t materialCount = std::clamp(static_cast<uint32_t>(settings.materials.size()), 1u,
            TerrainSurfaceMaps::kMaxMaterials);

        // 凹みは周りの平均との差。平均は積分画像から引く
        const int32_t radius = (std::max)(1, static_cast<int32_t>(std::lround(settings.concavityRadius / field.spacing)));
        const int32_t z0 = (std::max)(0, static_cast<int32_t>(area.z0) - radius);
        const int32_t z1 = (std::min)(last, static_cast<int32_t>(area.z1) + radius);
        const int32_t x0 = (std::max)(0, static_cast<int32_t>(area.x0) - radius);
        const int32_t x1 = (std::min)(last, static_cast<int32_t>(area.x1) + radius);
        const int32_t width = x1 - x0 + 1;
        const int32_t depth = z1 - z0 + 1;
        std::vector<double> integral(static_cast<size_t>(width + 1) * (depth + 1), 0.0);
        const auto at = [&](int32_t ix, int32_t iz) -> double& {
            return integral[static_cast<size_t>(iz) * (width + 1) + ix];
        };
        for (int32_t z = 0; z < depth; ++z) {
            double row = 0.0;
            for (int32_t x = 0; x < width; ++x) {
                row += field.HeightAt(x0 + x, z0 + z);
                at(x + 1, z + 1) = at(x + 1, z) + row;
            }
        }
        const auto meanAround = [&](int32_t x, int32_t z) {
            const int32_t ax = (std::max)(x - radius, x0) - x0;
            const int32_t bx = (std::min)(x + radius, x1) - x0 + 1;
            const int32_t az = (std::max)(z - radius, z0) - z0;
            const int32_t bz = (std::min)(z + radius, z1) - z0 + 1;
            const double total = at(bx, bz) - at(ax, bz) - at(bx, az) + at(ax, az);
            return static_cast<float>(total / static_cast<double>((bx - ax) * (bz - az)));
        };

        std::vector<PreparedRule> rules;
        for (const TerrainSurfaceRule& rule : settings.surfaceRules) {
            if (!rule.enabled || rule.strength <= 0.0f) {
                continue;
            }
            PreparedRule& prepared = rules.emplace_back();
            prepared.rule = rule;
            prepared.noise.SetSeed(rule.noiseSeed);
            prepared.noise.SetNoiseType(FastNoiseLite::NoiseType_OpenSimplex2);
            prepared.noise.SetFractalType(FastNoiseLite::FractalType_FBm);
            prepared.noise.SetFractalOctaves(3);
            prepared.noise.SetFrequency(1.0f / rule.noiseScale);
        }

        std::array<Vector3, TerrainSurfaceMaps::kMaxMaterials> colors;
        colors.fill(Vector3{ kFallbackGray, kFallbackGray, kFallbackGray });
        for (size_t i = 0; i < averageColors.size() && i < colors.size(); ++i) {
            colors[i] = averageColors[i];
        }

        std::vector<uint32_t> rows(area.z1 - area.z0 + 1);
        std::iota(rows.begin(), rows.end(), area.z0);
        std::for_each(std::execution::par, rows.begin(), rows.end(), [&](uint32_t z) {
            std::array<float, TerrainSurfaceMaps::kMaxMaterials> weights{};
            const int32_t iz = static_cast<int32_t>(z);
            for (uint32_t x = area.x0; x <= area.x1; ++x) {
                const int32_t ix = static_cast<int32_t>(x);
                const size_t index = static_cast<size_t>(z) * resolution + x;
                const float height = field.HeightAt(ix, iz);
                const float gradientX = (field.HeightAt(ix + 1, iz) - field.HeightAt(ix - 1, iz)) / (2.0f * field.spacing);
                const float gradientZ = (field.HeightAt(ix, iz + 1) - field.HeightAt(ix, iz - 1)) / (2.0f * field.spacing);
                const float slope = std::atan(std::sqrt(gradientX * gradientX + gradientZ * gradientZ)) * kRadiansToDegrees;
                const float concavity = meanAround(ix, iz) - height;

                const auto overlay = [&](uint32_t material, float amount) {
                    for (uint32_t m = 0; m < materialCount; ++m) {
                        weights[m] *= 1.0f - amount;
                    }
                    weights[material] += amount;
                };
                weights.fill(0.0f);
                weights[0] = 1.0f;
                for (const PreparedRule& prepared : rules) {
                    const TerrainSurfaceRule& rule = prepared.rule;
                    float amount = rule.strength * rule.slope.Evaluate(slope) * rule.height.Evaluate(height)
                        * rule.concavity.Evaluate(concavity);
                    if (amount > 0.0f && rule.noise) {
                        const float noise = prepared.noise.GetNoise(static_cast<float>(x) * field.spacing,
                            static_cast<float>(z) * field.spacing) * 0.5f + 0.5f;
                        const float threshold = 1.0f - rule.noiseCoverage;
                        amount *= MathCore::SmoothStep(threshold - rule.noiseFeather * 0.5f,
                            threshold + rule.noiseFeather * 0.5f, noise);
                    }
                    if (amount > 0.0f) {
                        overlay((std::min)(static_cast<uint32_t>(rule.material), materialCount - 1), amount);
                    }
                }
                const uint16_t painted = maps.paint[index];
                if ((painted & 0xFFu) != 0) {
                    overlay((std::min)(static_cast<uint32_t>((painted & 0xFFu) - 1), materialCount - 1),
                        static_cast<float>(painted >> 8) / 255.0f);
                }

                // 重みの大きい 2 つ
                uint32_t first = 0;
                for (uint32_t m = 1; m < materialCount; ++m) {
                    if (weights[m] > weights[first]) {
                        first = m;
                    }
                }
                uint32_t second = first;
                for (uint32_t m = 0; m < materialCount; ++m) {
                    if (m != first && (second == first || weights[m] > weights[second])) {
                        second = m;
                    }
                }
                const float total = weights[first] + (second != first ? weights[second] : 0.0f);
                const float upper = (second != first && total > 0.0f) ? weights[second] / total : 0.0f;
                maps.control[index] = TerrainSurfaceMaps::PackControl(first, second, upper, maps.grassCut[index]);

                const Vector3 color = colors[first] * (1.0f - upper) + colors[second] * upper;
                const float occlusion = 1.0f - kConcavityDarkness * std::clamp(concavity / kConcavityDarkDepth, 0.0f, 1.0f);
                maps.color[index] = PackColor(color, occlusion);
            }
        });
        if (area.x0 == 0 && area.z0 == 0 && area.x1 == resolution - 1 && area.z1 == resolution - 1) {
            const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
            Logger::GetInstance().Logf(LogLevel::Info, LogCategory::Graphics, "地形の地表を焼きました（{}x{}・材質 {}・規則 {}・{:.0f}ms）",
                resolution, resolution, materialCount, rules.size(), elapsed);
        }
    }

    Rect Paint(const TerrainHeightfield& field, TerrainSurfaceMaps& maps, uint32_t material,
               float centerX, float centerZ, float radius, float strength)
    {
        Rect changed{ 1, 1, 0, 0 };
        if (!field.IsValid() || !maps.IsValid() || maps.resolution != field.resolution || radius <= 0.0f) {
            return changed;
        }
        const bool erase = material >= TerrainSurfaceMaps::kMaxMaterials;
        const int32_t last = static_cast<int32_t>(field.resolution) - 1;
        const int32_t x0 = (std::max)(0, static_cast<int32_t>(std::floor((centerX - radius) / field.spacing)));
        const int32_t x1 = (std::min)(last, static_cast<int32_t>(std::ceil((centerX + radius) / field.spacing)));
        const int32_t z0 = (std::max)(0, static_cast<int32_t>(std::floor((centerZ - radius) / field.spacing)));
        const int32_t z1 = (std::min)(last, static_cast<int32_t>(std::ceil((centerZ + radius) / field.spacing)));
        if (x0 > x1 || z0 > z1) {
            return changed;
        }
        for (int32_t z = z0; z <= z1; ++z) {
            for (int32_t x = x0; x <= x1; ++x) {
                const float dx = static_cast<float>(x) * field.spacing - centerX;
                const float dz = static_cast<float>(z) * field.spacing - centerZ;
                const float falloff = 1.0f - MathCore::SmoothStep(radius * 0.3f, radius, std::sqrt(dx * dx + dz * dz));
                const float amount = strength * falloff;
                if (amount <= 0.0f) {
                    continue;
                }
                uint16_t& painted = maps.paint[static_cast<size_t>(z) * field.resolution + x];
                const uint32_t current = painted & 0xFFu;
                float value = static_cast<float>(painted >> 8) / 255.0f;
                uint32_t target = current;
                if (erase || (current != 0 && current != material + 1)) {
                    // 別の材質を塗ってあれば、その分を先に減らす
                    value -= amount;
                    if (value <= 0.0f) {
                        target = erase ? 0 : material + 1;
                        value = erase ? 0.0f : -value;
                    }
                } else {
                    target = material + 1;
                    value = (std::min)(1.0f, value + amount);
                }
                const uint32_t byte = static_cast<uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
                painted = static_cast<uint16_t>(byte == 0 ? 0u : (target | (byte << 8)));
            }
        }
        return Rect{ static_cast<uint32_t>(x0), static_cast<uint32_t>(z0), static_cast<uint32_t>(x1), static_cast<uint32_t>(z1) };
    }

    Rect CutGrass(const TerrainHeightfield& field, TerrainSurfaceMaps& maps,
                  float centerX, float centerZ, float radius, float strength, bool restore)
    {
        Rect changed{ 1, 1, 0, 0 };
        if (!field.IsValid() || !maps.IsValid() || maps.resolution != field.resolution || radius <= 0.0f) {
            return changed;
        }
        const int32_t last = static_cast<int32_t>(field.resolution) - 1;
        const int32_t x0 = (std::max)(0, static_cast<int32_t>(std::floor((centerX - radius) / field.spacing)));
        const int32_t x1 = (std::min)(last, static_cast<int32_t>(std::ceil((centerX + radius) / field.spacing)));
        const int32_t z0 = (std::max)(0, static_cast<int32_t>(std::floor((centerZ - radius) / field.spacing)));
        const int32_t z1 = (std::min)(last, static_cast<int32_t>(std::ceil((centerZ + radius) / field.spacing)));
        if (x0 > x1 || z0 > z1) {
            return changed;
        }
        for (int32_t z = z0; z <= z1; ++z) {
            for (int32_t x = x0; x <= x1; ++x) {
                const float dx = static_cast<float>(x) * field.spacing - centerX;
                const float dz = static_cast<float>(z) * field.spacing - centerZ;
                const float falloff = 1.0f - MathCore::SmoothStep(radius * 0.3f, radius, std::sqrt(dx * dx + dz * dz));
                const float amount = strength * falloff;
                if (amount <= 0.0f) {
                    continue;
                }
                const size_t index = static_cast<size_t>(z) * field.resolution + x;
                const float current = static_cast<float>(maps.grassCut[index]) / 255.0f;
                const float value = std::clamp(restore ? current - amount : current + amount, 0.0f, 1.0f);
                const auto cut = static_cast<uint8_t>(std::lround(value * 255.0f));
                maps.grassCut[index] = cut;
                maps.control[index] = TerrainSurfaceMaps::WithGrassCut(maps.control[index], cut);
            }
        }
        return Rect{ static_cast<uint32_t>(x0), static_cast<uint32_t>(z0), static_cast<uint32_t>(x1), static_cast<uint32_t>(z1) };
    }
}

#endif
