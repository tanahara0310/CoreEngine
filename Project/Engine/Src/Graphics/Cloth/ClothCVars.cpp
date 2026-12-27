#include "pch.h"
#include "ClothCVars.h"

namespace CoreEngine
{
    namespace ClothCVars
    {
        CVar<bool> Enabled{ "r.Cloth.Enabled", true,
            "布（Cloth）を動かす。off にすると全部の布が最初の形で止まる" };
        CVar<int> SubstepRate{ "r.Cloth.SubstepRate", 480,
            "布の計算を 1 秒あたり何回に分けるか。大きいほど伸びにくい。小さくすると軽くなる",
            CVarRange{ 60.0f, 1920.0f } };
        CVar<int> MaxSubsteps{ "r.Cloth.MaxSubsteps", 16,
            "布の計算を 1 フレームで分ける回数の上限（2 回ずつ増やすので、偶数に切り下げて使う）",
            CVarRange{ 2.0f, 64.0f } };
        CVar<int> MaxTriangles{ "r.Cloth.MaxTriangles", 256,
            "メッシュの形のコライダーから、布 1 枚に渡す三角形の数の上限。多いほど重い",
            CVarRange{ 0.0f, 2048.0f } };
        CVar<bool> ClothCollision{ "r.Cloth.ClothCollision", true,
            "布どうしの当たりを計算する（「布どうしの間隔」が 0 より大きい布だけ）。off にすると全部の布がすり抜ける" };
        CVar<float> HalfRateDistance{ "r.Cloth.HalfRateDistance", 20.0f,
            "これより遠い布は、分ける回数を半分にする [m]。0 で半分にしない。望遠では、大きく映るぶん遠くまで細かく計算する",
            CVarRange{ 0.0f, 500.0f } };
        CVar<float> UpdateDistance{ "r.Cloth.UpdateDistance", 50.0f,
            "これより遠い布は計算を止める [m]。0 で止めない。望遠では、大きく映るぶん遠くまで動かす",
            CVarRange{ 0.0f, 1000.0f } };
        CVar<bool> RestOffscreen{ "r.Cloth.RestOffscreen", true,
            "画面にも影にも入っていない布の計算を止める（固定した所が無く、どこまでも動く布は止めない）" };
        CVar<bool> DebugDraw{ "r.Cloth.DebugDraw", false,
            "布の粒子と制約を線で見る（緑=縦横・青=斜め・黄=曲がり・赤=5% より伸びた縦横・十字=固定した粒子・白=当たる物）",
            CVarRange{}, CVarFlags::NoSave };
    }
}
