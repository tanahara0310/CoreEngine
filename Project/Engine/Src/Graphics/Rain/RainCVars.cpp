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
        CVar<float> TiltDegrees{ "r.Rain.TiltDegrees", 10.0f,
            "雨の傾き [度]。風（r.Wind.Direction）が吹いていく向きへ倒れる。風下の壁や、物の風下側の地面には雨が当たらない",
            CVarRange{ 0.0f, 45.0f } };
        CVar<int> DebugView{ "r.Rain.DebugView", 0,
            "確かめの表示（0 = なし・1 = 雨が当たる所を青、当たらない所を赤で塗る）",
            CVarRange{ 0.0f, 1.0f } };
    }
}
