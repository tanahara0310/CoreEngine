#include "pch.h"
#include "DecalCVars.h"

namespace CoreEngine
{
    namespace DecalCVars
    {
        CVar<bool> Enabled{ "r.Decal.Enabled", true,
            "デカール（汚れ・ひび・ポスターなどを面に貼る）を描く" };
        CVar<float> DistanceScale{ "r.Decal.DistanceScale", 1.0f,
            "デカールの「見える距離」に掛ける倍率。小さくすると近くの物だけになって軽くなる",
            CVarRange{ 0.0f, 4.0f } };
    }
}
