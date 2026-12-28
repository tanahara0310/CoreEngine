#include "pch.h"
#include "RainCVars.h"

namespace CoreEngine
{
    namespace RainCVars
    {
        CVar<bool> Enabled{ "r.Rain.Enabled", false,
            "雨を使う（地面や壁が濡れ、くぼみに水がたまる）" };
        CVar<float> Amount{ "r.Rain.Amount", 0.5f,
            "雨の強さ（0 = 降っていない・0.5 = ふつう・1 = 土砂降り）。強いほど早く濡れ、波紋が増える。0.2 より弱いと、水たまりは増えない",
            CVarRange{ 0.0f, 1.0f } };
        CVar<float> InitialWetness{ "r.Rain.InitialWetness", 1.0f,
            "シーンが始まったときの、面の濡れ（0 = 乾いている・1 = 濡れきっている）。停止中のエディタにはこの姿が出る",
            CVarRange{ 0.0f, 1.0f } };
        CVar<float> InitialPuddles{ "r.Rain.InitialPuddles", 1.0f,
            "シーンが始まったときの、水たまりのたまり具合（0 = 無い・1 = r.Rain.PuddleAmount までたまっている）。停止中のエディタにはこの姿が出る",
            CVarRange{ 0.0f, 1.0f } };
        CVar<float> WetRoughness{ "r.Rain.WetRoughness", 0.4f,
            "濡れきった面の粗さの上限。小さいほどつやが出る。0.4 より大きいと、レイトレーシング反射の映り込みが弱くなる",
            CVarRange{ 0.05f, 1.0f } };
        CVar<float> WetAlbedoScale{ "r.Rain.WetAlbedoScale", 0.62f,
            "濡れきった面の色に掛ける倍率。小さいほど暗い。ざらざらした面ほど効き、金属やガラスの色は変わらない",
            CVarRange{ 0.2f, 1.0f } };
        CVar<float> PuddleAmount{ "r.Rain.PuddleAmount", 0.3f,
            "いっぱいにたまったときに、平らな地面の何割が水たまりになるか。くぼみや縁石の際には、これより多くたまる",
            CVarRange{ 0.0f, 1.0f } };
        CVar<float> PuddleSize{ "r.Rain.PuddleSize", 1.7f,
            "水たまり 1 つの大きさの目安 [m]", CVarRange{ 0.3f, 10.0f } };
        CVar<float> PuddleRoughness{ "r.Rain.PuddleRoughness", 0.03f,
            "水たまりの粗さ。小さいほど、まわりの物がくっきり映る", CVarRange{ 0.01f, 0.4f } };
        CVar<float> TimeScale{ "r.Rain.TimeScale", 1.0f,
            "濡れる・乾く速さの倍率。1 なら、強さ 1 の雨で 20 秒で濡れきって 2 分で水たまりがいっぱいになり、止むと道が 3 分・水たまりが 10 分で乾く",
            CVarRange{ 0.0f, 100.0f } };
        CVar<float> TiltDegrees{ "r.Rain.TiltDegrees", 10.0f,
            "雨の傾き [度]。風（r.Wind.Direction）が吹いていく向きへ倒れる。風下の壁や、物の風下側の地面には雨が当たらない",
            CVarRange{ 0.0f, 45.0f } };
        CVar<int> MaxDrops{ "r.Rain.MaxDrops", 12000,
            "強さ 1 の雨で描く雨粒の数（0 で描かない）。カメラの前 24m に降らせる", CVarRange{ 0.0f, 30000.0f } };
        CVar<int> MaxSplashes{ "r.Rain.MaxSplashes", 3000,
            "強さ 1 の雨で描く、地面で跳ねる水の数（0 で描かない）", CVarRange{ 0.0f, 10000.0f } };
        CVar<int> DebugView{ "r.Rain.DebugView", 0,
            "確かめの表示（0 = なし・1 = 雨が当たる所を青、当たらない所を赤で塗る・2 = 水たまりを青で塗る・3 = 地面の形。くぼみを青、出っ張りを橙、水がとどまらない所を暗く塗る）",
            CVarRange{ 0.0f, 3.0f } };
    }
}
