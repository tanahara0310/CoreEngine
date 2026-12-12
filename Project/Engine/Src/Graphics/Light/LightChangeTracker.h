#pragma once

#include <vector>

#include "Graphics/Light/Light.h"
#include "Math/Vector/Vector3.h"

namespace CoreEngine
{
    class LightManager;

    /// @brief ライトの照らし方が、基準にした状態から決めた量より変わったかを見る
    /// @details 向き・位置・届く距離・色×強さ・入り切り・ライトの数を比べる。
    ///          変わったと答えたときは、その時のライトを新しい基準にする。
    class LightChangeTracker {
    public:
        /// @brief 変わったとみなす量
        struct Thresholds {
            float angleDegrees = 1.0f;   ///< 向きの変化 [度]（平行光源・スポット・エリア）
            float distance = 0.25f;      ///< 位置と届く距離の変化 [m]（点光源・スポット・エリア）
            float radianceRatio = 0.05f; ///< 色×強さの差の、大きい方に対する割合
        };

        /// @brief 今のライトを基準と比べる
        /// @return どれかが閾値を超えたら true で、基準を今のライトに置き換える。基準が無いときは基準を取って false
        bool Update(const LightManager& lights, const Thresholds& thresholds);

        /// @brief 基準を捨てる（次の Update で取り直す）
        void Reset() { hasReference_ = false; }

    private:
        /// @brief 比べる値（平行光源は並び順、ほかはハンドルで同じライトとみなす）
        struct Entry {
            LightType type = LightType::Point;
            LightHandle handle{};
            bool enabled = false;
            Vector3 position{};
            Vector3 direction{};
            Vector3 radiance{}; ///< color × intensity
            float range = 0.0f;
        };

        /// @brief 2 つの状態の差が閾値を超えるか
        static bool Differs(const Entry& a, const Entry& b, const Thresholds& thresholds, float cosAngle);

        std::vector<Entry> reference_;
        std::vector<Entry> current_;
        bool hasReference_ = false;
    };
}
