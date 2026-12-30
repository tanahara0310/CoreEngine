#include "pch.h"
#include "LightData.h"

#include <cmath>
#include <cstring>

namespace CoreEngine
{
    float LocalLightData::GetExtentRadius() const
    {
        return std::sqrt(halfWidth * halfWidth + halfHeight * halfHeight);
    }

    bool LocalLightData::operator==(const LocalLightData& other) const
    {
        return std::memcmp(this, &other, sizeof(LocalLightData)) == 0;
    }
}
