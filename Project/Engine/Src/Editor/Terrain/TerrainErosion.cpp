#include "pch.h"
#ifdef CORE_EDITOR
#include "TerrainErosion.h"

#include "Utility/Logger/Logger.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <execution>
#include <random>

namespace CoreEngine::TerrainErosion
{
    namespace
    {
        /// @brief 高さの単位にするマスの数（この数のマスの長さを高さの 1 にして回す）
        constexpr float kUnitCells = 64.0f;

        /// @brief 1 粒の雨粒が運べる土の最低量（緩い所でも少しは削る）
        constexpr float kMinCapacity = 0.01f;

        /// @brief 下る勢いの付き方
        constexpr float kGravity = 4.0f;

        /// @brief 雨粒を落とす回を分ける数（区画ごとに少しずつ交互に落とし、区画の境に筋を残さない）
        constexpr int kRounds = 16;

        /// @brief 削る範囲の重み（中心ほど重く、合計が 1）
        struct Brush
        {
            std::vector<int> dx;
            std::vector<int> dz;
            std::vector<float> weight;
        };

        Brush MakeBrush(int radius)
        {
            Brush brush;
            float total = 0.0f;
            for (int z = -radius; z <= radius; ++z) {
                for (int x = -radius; x <= radius; ++x) {
                    const float distance = std::sqrt(static_cast<float>(x * x + z * z));
                    if (distance < static_cast<float>(radius)) {
                        const float weight = 1.0f - distance / static_cast<float>(radius);
                        brush.dx.push_back(x);
                        brush.dz.push_back(z);
                        brush.weight.push_back(weight);
                        total += weight;
                    }
                }
            }
            for (float& weight : brush.weight) {
                weight /= total;
            }
            return brush;
        }

        struct Surface
        {
            float height;
            float gradientX;
            float gradientZ;
        };

        /// @brief 点の高さと傾きを周りの 4 つのサンプルから求める
        Surface Sample(const float* map, int resolution, float x, float z)
        {
            const int cellX = static_cast<int>(x);
            const int cellZ = static_cast<int>(z);
            const float u = x - static_cast<float>(cellX);
            const float v = z - static_cast<float>(cellZ);
            const size_t index = static_cast<size_t>(cellZ) * resolution + cellX;
            const float h00 = map[index];
            const float h10 = map[index + 1];
            const float h01 = map[index + resolution];
            const float h11 = map[index + resolution + 1];
            Surface surface;
            surface.gradientX = (h10 - h00) * (1.0f - v) + (h11 - h01) * v;
            surface.gradientZ = (h01 - h00) * (1.0f - u) + (h11 - h10) * u;
            surface.height = h00 * (1.0f - u) * (1.0f - v) + h10 * u * (1.0f - v) + h01 * (1.0f - u) * v + h11 * u * v;
            return surface;
        }

        /// @brief 1 粒の雨粒を寿命まで転がす
        void RunDroplet(float* map, int resolution, const TerrainErosionParams& p, const Brush& brush, float x, float z)
        {
            float directionX = 0.0f;
            float directionZ = 0.0f;
            float speed = 1.0f;
            float water = 1.0f;
            float sediment = 0.0f;
            const float limit = static_cast<float>(resolution - 1);
            for (int step = 0; step < p.lifetime; ++step) {
                const int cellX = static_cast<int>(x);
                const int cellZ = static_cast<int>(z);
                const float u = x - static_cast<float>(cellX);
                const float v = z - static_cast<float>(cellZ);
                const Surface here = Sample(map, resolution, x, z);

                directionX = directionX * p.inertia - here.gradientX * (1.0f - p.inertia);
                directionZ = directionZ * p.inertia - here.gradientZ * (1.0f - p.inertia);
                const float length = std::sqrt(directionX * directionX + directionZ * directionZ);
                if (length <= 1e-12f) {
                    break;
                }
                directionX /= length;
                directionZ /= length;
                x += directionX;
                z += directionZ;
                if (x < 0.0f || z < 0.0f || x >= limit || z >= limit) {
                    break;
                }

                const float drop = Sample(map, resolution, x, z).height - here.height;
                const float capacity = (std::max)(-drop * speed * water * p.capacity, kMinCapacity);
                const size_t index = static_cast<size_t>(cellZ) * resolution + cellX;
                if (sediment > capacity || drop > 0.0f) {
                    // 登りに掛かったら窪みを埋めるだけ、運べる量を超えたら超えた分を、元のマスの 4 隅に積もらせる
                    const float amount = drop > 0.0f ? (std::min)(drop, sediment) : (sediment - capacity) * p.depositSpeed;
                    sediment -= amount;
                    map[index] += amount * (1.0f - u) * (1.0f - v);
                    map[index + 1] += amount * u * (1.0f - v);
                    map[index + resolution] += amount * (1.0f - u) * v;
                    map[index + resolution + 1] += amount * u * v;
                } else {
                    // 下った高さより多くは削らない
                    const float amount = (std::min)((capacity - sediment) * p.erodeSpeed, -drop);
                    for (size_t i = 0; i < brush.weight.size(); ++i) {
                        const int bx = cellX + brush.dx[i];
                        const int bz = cellZ + brush.dz[i];
                        if (bx < 0 || bz < 0 || bx >= resolution || bz >= resolution) {
                            continue;
                        }
                        float& cell = map[static_cast<size_t>(bz) * resolution + bx];
                        const float taken = (std::min)(amount * brush.weight[i], cell);
                        cell -= taken;
                        sediment += taken;
                    }
                }
                speed = std::sqrt((std::max)(0.0f, speed * speed + drop * kGravity));
                water *= 1.0f - p.evaporateSpeed;
            }
        }
    }

    void Run(std::vector<float>& heights, uint32_t resolution, float spacing, const TerrainErosionParams& params)
    {
        const size_t count = static_cast<size_t>(resolution) * resolution;
        if (heights.size() != count || resolution < 3 || params.droplets <= 0.0f) {
            return;
        }
        const auto started = std::chrono::steady_clock::now();

        // いちばん低い所を 0 に、kUnitCells マスの長さを 1 にした高さで回す
        const float base = *std::min_element(heights.begin(), heights.end());
        const float unit = kUnitCells * spacing;
        for (float& height : heights) {
            height = (height - base) / unit;
        }

        const int size = static_cast<int>(resolution);
        const Brush brush = MakeBrush(params.radius);
        // 同じ組の区画どうしは区画 1 つ分離れる。雨粒が区画の外へ出て届く幅の 2 倍より広くして、並列で触れ合わないようにする
        const int tile = (std::max)(32, 2 * (params.lifetime + params.radius + 2));
        const int tiles = (size - 1 + tile - 1) / tile;
        std::vector<std::mt19937> random(static_cast<size_t>(tiles) * tiles);
        for (size_t i = 0; i < random.size(); ++i) {
            random[i].seed(static_cast<uint32_t>(params.seed) * 2654435761u + static_cast<uint32_t>(i) * 40503u + 1u);
        }
        std::array<std::vector<int>, 4> groups;
        for (int tz = 0; tz < tiles; ++tz) {
            for (int tx = 0; tx < tiles; ++tx) {
                groups[static_cast<size_t>((tx & 1) | ((tz & 1) << 1))].push_back(tz * tiles + tx);
            }
        }

        size_t total = 0;
        std::vector<int> perTile(random.size());
        for (int t = 0; t < static_cast<int>(perTile.size()); ++t) {
            const int width = (std::min)((t % tiles + 1) * tile, size - 1) - (t % tiles) * tile;
            const int depth = (std::min)((t / tiles + 1) * tile, size - 1) - (t / tiles) * tile;
            perTile[static_cast<size_t>(t)] = static_cast<int>(params.droplets * static_cast<float>(width * depth));
            total += static_cast<size_t>(perTile[static_cast<size_t>(t)]);
        }

        float* const map = heights.data();
        for (int round = 0; round < kRounds; ++round) {
            for (const std::vector<int>& group : groups) {
                std::for_each(std::execution::par, group.begin(), group.end(), [&](int t) {
                    const int tx = t % tiles;
                    const int tz = t / tiles;
                    const int dropsInTile = perTile[static_cast<size_t>(t)];
                    const int begin = dropsInTile * round / kRounds;
                    const int end = dropsInTile * (round + 1) / kRounds;
                    std::mt19937& engine = random[static_cast<size_t>(t)];
                    std::uniform_real_distribution<float> pickX(static_cast<float>(tx * tile),
                        static_cast<float>((std::min)((tx + 1) * tile, size - 1)));
                    std::uniform_real_distribution<float> pickZ(static_cast<float>(tz * tile),
                        static_cast<float>((std::min)((tz + 1) * tile, size - 1)));
                    for (int n = begin; n < end; ++n) {
                        const float x = pickX(engine);
                        const float z = pickZ(engine);
                        RunDroplet(map, size, params, brush, x, z);
                    }
                });
            }
        }

        for (float& height : heights) {
            height = base + height * unit;
        }
        const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        Logger::GetInstance().Logf(LogLevel::Info, LogCategory::Graphics, "地形を浸食しました（{}x{}・雨粒 {} 粒・{:.0f}ms）",
            resolution, resolution, total, elapsed);
    }
}

#endif
