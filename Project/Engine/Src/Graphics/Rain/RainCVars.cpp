#include "pch.h"
#include "RainCVars.h"

namespace CoreEngine
{
    namespace RainCVars
    {
        CVar<bool> Enabled{ "r.Rain.Enabled", false,
            "雨を使う（地面や壁が濡れる）" };
        CVar<float> InitialWetness{ "r.Rain.InitialWetness", 1.0f,
            "シーンが始まったときの、面の濡れ（0 = 乾いている・1 = 濡れきっている）。停止中のエディタにはこの姿が出る",
            CVarRange{ 0.0f, 1.0f } };
        CVar<float> WetRoughness{ "r.Rain.WetRoughness", 0.4f,
            "濡れきった面の粗さの上限。小さいほどつやが出る。0.4 より大きいと、レイトレーシング反射の映り込みが弱くなる",
            CVarRange{ 0.05f, 1.0f } };
        CVar<float> WetAlbedoScale{ "r.Rain.WetAlbedoScale", 0.62f,
            "濡れきった面の色に掛ける倍率。小さいほど暗い。ざらざらした面ほど効き、金属やガラスの色は変わらない",
            CVarRange{ 0.2f, 1.0f } };
    }
}
