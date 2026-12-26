#pragma once

#include "Math/Geometry/Shapes.h"
#include "Math/Vector/Vector3.h"

#include <cstdint>
#include <vector>

namespace CoreEngine
{
    class LightManager;
    struct ViewInfo;

    /// @brief 布 1 枚を、このフレームでどれだけ細かく計算するか
    enum class ClothRate : uint8_t {
        Rest = 0, ///< 計算しない（最後の形のまま、持ち主と一緒に動く）
        Half = 1, ///< 1 フレームを分ける回数を半分にする
        Full = 2,
    };

    /// @brief 画面に映るか・影が映るか・カメラからの距離で、布ごとの計算の細かさを選ぶ
    class ClothScheduler {
    public:
        /// @param view 画面のビュー（この間、生きていること。無ければ、どの布も Full にする）
        /// @param lights 影を落とすライト（無ければ影は見ない）
        ClothScheduler(const ViewInfo* view, const LightManager* lights);

        /// @param bounds 布が届く範囲（ワールド。無効なら Full）
        /// @param restsOffscreen 画面にも影にも入っていなければ休ませるか
        /// @param previous 前のフレームの細かさ（境目で行き来しないように、細かい方へ戻る距離を少し近くする）
        ClothRate Select(const BoundingBox& bounds, bool restsOffscreen, ClothRate previous) const;

        /// @brief 休ませる距離へ近づくほど小さくする、動ける距離の倍率（手前では 1、休ませる距離で 0）
        float GetMotionScale(const BoundingBox& bounds) const;

    private:
        /// @brief 局所ライトの光が届く球
        struct LightReach {
            Vector3 center{};
            float radius = 0.0f;
        };

        /// @brief カメラから範囲までの距離 [m]（望遠で大きく映るぶん、短くする）
        float GetViewDistance(const BoundingBox& bounds) const;
        /// @brief 範囲か、その影が画面に入るか
        bool IsSeen(const BoundingBox& bounds) const;

        const ViewInfo* view_ = nullptr;
        float magnification_ = 1.0f;          ///< 望遠で大きく映る倍率
        std::vector<Vector3> shadowSweeps_;   ///< 平行光源ごとの、影が伸びる向きと長さ [m]
        std::vector<LightReach> localLights_; ///< 画面に光が届く局所ライト
    };
}
