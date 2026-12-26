#pragma once

#include "Math/Vector/Vector3.h"
#include "Utility/JsonManager/JsonManager.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace CoreEngine
{
    /// @brief 手で塗った、布の場所ごとの動ける割合（0 で固定、1 でいちばん大きい動ける距離まで）
    /// @details 頂点の番号ではなく、モデルの元の位置で覚える。モデルを書き出し直して頂点の並びが変わっても、
    ///          近い所の値を使える。作った後は変えない。
    class ClothPaint {
    public:
        /// @param positions 塗った点の、モデルの元の位置
        /// @param ratios 点ごとの動ける割合（0〜1。positions と同じ数）
        ClothPaint(std::span<const Vector3> positions, std::span<const float> ratios);

        /// @brief いちばん近い点の動ける割合（点が無ければ 1）
        float Sample(const Vector3& position) const;

        json ToJson() const;
        /// @return 形が正しくなければ nullptr
        static std::shared_ptr<const ClothPaint> FromJson(const json& node);

    private:
        /// @brief 点を囲む箱を軸ごとに 65535 等分したマスの番号
        using Cell = std::array<uint16_t, 3>;

        ClothPaint() = default;
        void AddPoint(const Cell& cell, uint8_t ratio);
        Cell ToCell(const Vector3& position) const;
        static uint64_t ToKey(const Cell& cell);

        Vector3 min_{};
        Vector3 max_{};
        std::vector<Cell> cells_;
        std::vector<uint8_t> ratios_; ///< 0〜255 で 0〜1
        std::unordered_map<uint64_t, uint32_t> indices_; ///< マス → 点の番号
    };
}
