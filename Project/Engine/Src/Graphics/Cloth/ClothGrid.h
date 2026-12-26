#pragma once

#include "Math/Vector/Vector3.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace CoreEngine
{
    /// @brief 3 つの整数の組（空間を等分したマスの番号や、三角形の頂点の番号に使う）
    struct ClothCell {
        int64_t x = 0;
        int64_t y = 0;
        int64_t z = 0;
        bool operator==(const ClothCell&) const = default;
    };

    struct ClothCellHash {
        size_t operator()(const ClothCell& cell) const
        {
            uint64_t hash = uint64_t(cell.x) * 0x9E3779B97F4A7C15ull;
            hash = (hash ^ (hash >> 32) ^ uint64_t(cell.y)) * 0xBF58476D1CE4E5B9ull;
            hash = (hash ^ (hash >> 29) ^ uint64_t(cell.z)) * 0x94D049BB133111EBull;
            return size_t(hash ^ (hash >> 31));
        }
    };

    /// @brief 点をマスに分けて入れ、近くの点を探す
    class ClothPointGrid {
    public:
        /// @param cellSize マスの 1 辺（探す半径の 2 倍くらいにする）
        explicit ClothPointGrid(float cellSize) : inverseCell_(1.0f / cellSize) {}

        void Add(uint32_t index, const Vector3& position) { cells_[ToCell(position)].push_back({ index, position }); }

        /// @brief center から radius までにある点を回る
        /// @param fn (点の番号, 距離) を受け取る
        template <class F>
        void ForEachWithin(const Vector3& center, float radius, F&& fn) const
        {
            const Vector3 reach{ radius, radius, radius };
            const ClothCell low = ToCell(center - reach);
            const ClothCell high = ToCell(center + reach);
            for (int64_t z = low.z; z <= high.z; ++z) {
                for (int64_t y = low.y; y <= high.y; ++y) {
                    for (int64_t x = low.x; x <= high.x; ++x) {
                        const auto it = cells_.find({ x, y, z });
                        if (it == cells_.end()) {
                            continue;
                        }
                        for (const Point& point : it->second) {
                            if (const float distance = Distance(point.position, center); distance <= radius) {
                                fn(point.index, distance);
                            }
                        }
                    }
                }
            }
        }

    private:
        struct Point {
            uint32_t index = 0;
            Vector3 position{};
        };

        ClothCell ToCell(const Vector3& position) const
        {
            const auto index = [this](float value) { return int64_t(std::floor(value * inverseCell_)); };
            return { index(position.x), index(position.y), index(position.z) };
        }

        float inverseCell_ = 1.0f;
        std::unordered_map<ClothCell, std::vector<Point>, ClothCellHash> cells_;
    };
}
