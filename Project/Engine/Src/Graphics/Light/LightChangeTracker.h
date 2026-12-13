#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "Graphics/Light/EmissiveSource.h"
#include "Graphics/Light/Light.h"
#include "Math/Vector/Vector3.h"

namespace CoreEngine
{
    class LightManager;

    /// @brief ライトと光る物の照らし方が、基準にした状態から決めた量より変わったかを見る
    /// @details ライトは向き・位置・届く距離・色×強さ・入り切り、光る物は位置・大きさ・光る色を比べ、
    ///          ライトと光る物の数も比べる。変わったと答えたときは、その時の状態を新しい基準にする。
    class LightChangeTracker {
    public:
        /// @brief 変わったとみなす量
        struct Thresholds {
            float angleDegrees = 1.0f;   ///< 向きの変化 [度]（平行光源・スポット・エリア）
            float distance = 0.25f;      ///< 位置と届く距離・大きさの変化 [m]（点光源・スポット・エリア・光る物）
            float radianceRatio = 0.05f; ///< 色×強さ・光る色の差の、大きい方に対する割合
        };

        /// @brief 今のライトと光る物を基準と比べる
        /// @param emissives 光る物（並びは問わない。同じ id の物は並び順で見分ける）
        /// @return どれかが閾値を超えたら true で、基準を今の状態に置き換える。基準が無いときは基準を取って false
        bool Update(const LightManager& lights, std::span<const EmissiveSource> emissives, const Thresholds& thresholds);

        /// @brief 基準を捨てる（次の Update で取り直す）
        void Reset() { hasReference_ = false; }

    private:
        /// @brief 比べる値（平行光源は並び順、ほかのライトはハンドル、光る物は id で同じものとみなす）
        struct Entry {
            LightType type = LightType::Point;
            LightHandle handle{};
            bool emissive = false;  ///< 光る物か（type は Point として位置と大きさを比べる）
            uint64_t id = 0;        ///< 光る物の持ち主
            bool enabled = false;
            Vector3 position{};
            Vector3 direction{};
            Vector3 radiance{}; ///< color × intensity（光る物は光る色）
            float range = 0.0f; ///< 届く距離（光る物は大きさ）
        };

        /// @brief 2 つの状態の差が閾値を超えるか
        static bool Differs(const Entry& a, const Entry& b, const Thresholds& thresholds, float cosAngle);

        std::vector<Entry> reference_;
        std::vector<Entry> current_;
        bool hasReference_ = false;
    };
}
