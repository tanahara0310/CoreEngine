#pragma once

#include <array>
#include <cstdint>
#include <span>

#include "Graphics/Water/Query/WaterQuery.h"
#include "Physics/DisplacementCells.h"

namespace CoreEngine
{
    class WaterRippleSimulation;

    /// @brief 物が押しのけている水の形を覚え、前に入れた形からの変化を波紋の源として入れる
    /// @details 形を分けた 8 つの塊を上下の 2 つずつ組にした 4 本の柱で表す。柱ごとに、波紋を除いた水面より下にある高さ
    ///          （押しのけている深さ）を求め、柱の広さと同じ体積の盛り上がりにして、前に入れた盛り上がりを引いて今の盛り上がりを足す。
    ///          止まって浮いている物は何も入れず、進む・揺れる・沈む・浮き上がる分だけが波紋になる。
    ///          柱ごとに、そのフレームで水面を上下させた量を求めて、かき回した水の泡の源（AddObjectFoam）としても入れる。
    ///          柱が横へ速く動く間は、格子へ入れてある盛り上がりに速さで決めた割合を掛けて、描く高さから引く（AddObjectShape）。
    ///          水面の結果が届いていない塊がある間と、大きく飛んだフレームは、形を覚え直すだけで何も入れない。
    class WaterRippleFootprint {
    public:
        /// @brief 柱の数
        static constexpr uint32_t kColumnCount = 4;
        /// @brief 1 フレームでこれより大きく動いた柱は置き直したとみなす [m]
        static constexpr float kTeleportMeters = 1.0f;
        /// @brief 柱の横の速さをならす時間 [s]
        static constexpr float kSpeedSmoothingSeconds = 0.15f;
        /// @brief 盛り上がりを描く高さから引き始める速さと、全部引く速さ（柱の横の速さ ÷ √(重力 × ガウスの σ)）
        static constexpr float kShapeFroudeBegin = 0.5f;
        static constexpr float kShapeFroudeEnd = 1.5f;

        /// @brief 塊 1 つの今の置き場所と、その真上・真下の水面
        struct CellState {
            PlacedDisplacementCell placed{};
            WaterSample water{};
        };

        /// @brief 塊から柱の押しのけを求め、前に入れた形との差を源として足す（フレームに 1 回）
        /// @param strength     押しのけを波紋にする倍率（0 なら波紋を入れない）
        /// @param foamStrength 水面を上下させた量を泡の源にする倍率（0 なら泡を入れない。両方 0 なら覚えた形を捨てる）
        /// @param deltaSeconds 前の呼び出しからの時間 [s]（0 以下なら柱の速さを数え直さない）
        void Emit(
            WaterRippleSimulation& simulation, std::span<const CellState, kDisplacementCellCount> cells,
            float strength, float foamStrength, float deltaSeconds);

        /// @brief 覚えた形を捨てる（次の Emit は形を覚えるだけで何も入れない）
        void Reset() { hasPrevious_ = false; }

        /// @brief 最後に覚えた形が押しのけている水の体積 [m³]（倍率を掛ける前）
        float GetDisplacedVolume() const { return hasPrevious_ ? displacedVolume_ : 0.0f; }

    private:
        struct Column {
            float x = 0.0f;
            float y = 0.0f;      ///< 柱の中心の高さ [m]
            float z = 0.0f;
            float radius = 0.0f;    ///< 盛り上がりの半径 [m]（ガウスの σ の 2 倍）
            float depth = 0.0f;     ///< 押しのけている深さ [m]（波紋の倍率込み）
            float submerged = 0.0f; ///< 押しのけている深さ [m]（倍率を掛ける前）
        };

        /// @brief 柱の横の速さを数える位置と、ならした速さ
        struct Motion {
            float x = 0.0f;
            float z = 0.0f;
            float speed = 0.0f; ///< ならした横の速さ [m/s]
        };

        void RestartMotion(const std::array<Column, kColumnCount>& columns);
        void UpdateMotion(const std::array<Column, kColumnCount>& columns, float deltaSeconds);
        void SubtractMovingShapes(WaterRippleSimulation& simulation) const;

        std::array<Column, kColumnCount> previous_{};
        std::array<Motion, kColumnCount> motion_{};
        float displacedVolume_ = 0.0f;
        bool hasPrevious_ = false;
    };
}
