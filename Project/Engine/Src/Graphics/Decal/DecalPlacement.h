#pragma once

#include "Math/MathCore.h"

namespace CoreEngine
{
    /// @brief 面に貼るデカールの箱の行列を作る（中心 = 面の上の点、前 = 面の裏へ向かう向き）
    /// @details 立った面では、絵の上を世界の上に合わせる。寝た面（床・天井）では、絵の右を right に合わせる。
    /// @param normal 面の向き
    /// @param right 寝た面での、絵の右の向き
    /// @param rotation そこから絵を回す角度 [rad]（絵を見る側から見て左回り）
    Matrix4x4 MakeDecalMatrix(const Vector3& position, const Vector3& normal, const Vector3& right, float rotation);

    /// @brief 「貼るときの大きさ」に倍率を掛けた、箱の大きさ
    /// @details 奥行きは、大きくしたときだけ同じ割合で深くする。小さくしても浅くしない。
    Vector3 ScaleDecalSize(const Vector3& placeSize, float scale);

    /// @brief 箱の大きさに合う「見える距離」[m]（幅と高さの長い方 1m につき 100m、短くても 100m）
    float GetDecalVisibleDistance(const Vector3& size);
}
