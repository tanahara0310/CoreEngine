#pragma once

#include "Graphics/Cloth/ClothGpuTypes.h"
#include "Graphics/Cloth/ClothScheduler.h"
#include "Math/Vector/Vector3.h"
#include "Math/Vector/Vector4.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace CoreEngine
{
    struct ClothMesh;

    /// @brief 動ける距離に限りが無いときに、GPU へ渡す値 [m]
    inline constexpr float kClothUnlimitedDistance = 1.0e6f;

    /// @brief GPU から読み戻した布 1 枚の形と、伸びの測り
    struct ClothMeasurement {
        uint64_t id = 0;
        std::shared_ptr<const ClothMesh> mesh;
        std::vector<Vector3> positions;  ///< 粒子の位置（ワールド）
        std::vector<Vector3> targets;    ///< 粒子が付いていく先（ワールド）
        std::vector<ClothGpu::Collider> colliders; ///< 当たる球・カプセル・箱（ワールド）
        float averageStretch = 0.0f;     ///< 縦横の制約の伸びの平均（0.01 = 1%。縮みは 0 と数える）
        float maxStretch = 0.0f;         ///< いちばん伸びた縦横の制約の伸び
        uint32_t maxStretchParticle = 0; ///< その制約の粒子の番号
        float maxPenetration = 0.0f;     ///< 当たる球・カプセル・箱の中へ入った深さの最大 [m]
        float maxPinError = 0.0f;        ///< 固定した粒子が、付いていく先からずれた距離の最大 [m]
        float maxDistanceExcess = 0.0f;  ///< 動ける距離からはみ出した距離の最大 [m]
        bool isDistanceLimited = false;  ///< 動ける距離に限りがあるか
        ClothRate rate = ClothRate::Full; ///< このフレームの計算の細かさ
        uint32_t brokenCount = 0;        ///< 数でない値になって最初の形へ戻した粒子の数の合計
    };

    /// @brief 読み戻した布 1 枚の、測るための入力
    struct ClothMeasurementSource {
        uint64_t id = 0;
        std::shared_ptr<const ClothMesh> mesh;
        uint32_t particleBegin = 0;
        Vector3 origin{};      ///< 計算の座標の原点（ワールド）
        float maxDistance = 0.0f;
        ClothRate rate = ClothRate::Full;
        std::vector<ClothGpu::Collider> colliders;
    };

    /// @brief 読み戻した粒子の位置から、布 1 枚の伸びとずれを測る
    /// @param positions この布の粒子の位置（計算の座標）
    /// @param targets この布の粒子が付いていく先（計算の座標）
    ClothMeasurement MeasureCloth(
        const ClothMeasurementSource& source, const Vector4* positions, const ClothGpu::Target* targets);
}
