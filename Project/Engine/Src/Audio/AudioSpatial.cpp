#include "pch.h"
#include "Audio/AudioSpatial.h"

#include <algorithm>
#include <cmath>

namespace CoreEngine
{
    SpatialMix ComputeSpatialMix(const Vector3& toSource, const Vector3& listenerRight,
        float minDistance, float maxDistance, float blend)
    {
        const float distance = std::sqrt(
            toSource.x * toSource.x + toSource.y * toSource.y + toSource.z * toSource.z);

        // 減衰の始まりまでは下がらず、限界で 0 になるまで直線で下げる
        float falloff = 1.0f;
        const float span = maxDistance - minDistance;
        if (distance >= maxDistance && span > 0.0f) {
            falloff = 0.0f;
        }
        else if (distance > minDistance && span > 0.0f) {
            falloff = (maxDistance - distance) / span;
        }

        SpatialMix mix;
        // 「距離で変える」が途中の値なら、変えない側との間を取る
        mix.attenuation = 1.0f + blend * (falloff - 1.0f);
        if (distance > 0.0001f) {
            const float side = (toSource.x * listenerRight.x + toSource.y * listenerRight.y
                + toSource.z * listenerRight.z) / distance;
            mix.pan = std::clamp(side, -1.0f, 1.0f) * blend;
        }
        return mix;
    }
}
