#pragma once

#include "Math/Vector/Vector3.h"

namespace CoreEngine
{
    /// @brief 聞き手から見た音の大きさの倍率と左右
    struct SpatialMix {
        float attenuation = 1.0f;  ///< 音量に掛ける倍率（0〜1）
        float pan = 0.0f;          ///< 左右（-1 で左・1 で右）
    };

    /// @brief 聞き手から音までの向きで、距離で弱める倍率と左右を決める
    /// @details minDistance までは弱めず、maxDistance で 0 になるまで直線で下げる。左右は聞き手の右の向きへの割合。
    /// @param toSource 聞き手から音の位置への向き（長さは距離）
    /// @param listenerRight 聞き手の右の向き（長さ 1）
    /// @param blend 距離で変える割合（0 なら弱めず真ん中・1 なら計算のとおり）
    SpatialMix ComputeSpatialMix(const Vector3& toSource, const Vector3& listenerRight,
        float minDistance, float maxDistance, float blend);
}
