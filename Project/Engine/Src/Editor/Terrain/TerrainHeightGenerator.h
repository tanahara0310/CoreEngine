#pragma once
#ifdef CORE_EDITOR

#include "Graphics/Terrain/TerrainHeightfield.h"

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace CoreEngine::TerrainHeightGenerator
{
    /// @brief 浸食の層の結果を、その層までの設定ごとに控える（新しいものから 2 つ）
    class Cache
    {
    public:
        /// @brief 控えた高さ（無ければ nullptr）
        const std::vector<float>* Find(uint64_t key) const;

        void Store(uint64_t key, std::vector<float> heights);
        void Clear() { entries_.clear(); }

    private:
        std::vector<std::pair<uint64_t, std::vector<float>>> entries_;
    };

    /// @brief 作り方
    struct Options
    {
        Cache* cache = nullptr;                ///< 浸食の層の結果の控え（nullptr なら控えない）
        bool allowErosion = true;              ///< false なら、浸食を新しく回すことになるときは作らない
    };

    /// @brief 層を下から重ねた高さ [m]（z の行ごとに x の順）
    /// @return 浸食を回すことになり、それを許していなければ nullopt
    std::optional<std::vector<float>> GenerateHeights(const TerrainSettings& settings, const Options& options);

    /// @brief 高さ [m] にブラシで盛った分を足し、16bit の高さの図にする
    /// @param brushDelta 空なら足さない
    TerrainHeightfield Quantize(const TerrainSettings& settings, const std::vector<float>& heights,
                                const std::vector<float>& brushDelta);

    /// @brief 16bit の高さの図を高さ [m] へ戻す
    std::vector<float> Dequantize(const TerrainHeightfield& field);
}

#endif
