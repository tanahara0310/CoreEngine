#include "pch.h"
#include "TerrainCVars.h"

namespace CoreEngine
{
    namespace TerrainCVars
    {
        CVar<float> ProxyError{ "r.Terrain.ProxyError", 0.02f,
            "区画のモデル（影・水の映り込み・当たりに使う形）が、高さの図からずれてよい上限 [m]。変えたら地形を作り直すと効く",
            CVarRange{ 0.001f, 1.0f } };
        CVar<bool> DebugLevels{ "r.Terrain.DebugLevels", false,
            "地形を、カメラを囲む格子の段ごとの色で塗る" };
        CVar<bool> SurfacePhoto{ "r.Terrain.Surface.Photo", true,
            "近くの地表を材質の画像で塗る。外すと全部を色の図（材質の平均の色）で塗る" };
        CVar<float> SurfaceNearDistance{ "r.Terrain.Surface.NearDistance", 140.0f,
            "これより近くの地表を材質の画像で塗る距離 [m]。その 1/4 の幅で色の図へ移る",
            CVarRange{ 10.0f, 2000.0f } };
        CVar<bool> SurfaceHexTiling{ "r.Terrain.Surface.HexTiling", true,
            "材質の画像を六角タイルで読み、六角ごとに回してずらした 3 か所を混ぜて繰り返しを崩す" };
        CVar<bool> SurfaceMacro{ "r.Terrain.Surface.Macro", true,
            "材質の画像を 6.1 倍と 29.3 倍の大きさでも読み、広い範囲の明暗のむらを足す" };
        CVar<bool> SurfaceCliff{ "r.Terrain.Surface.Cliff", true,
            "急な斜面（44° から 53° で移る）は材質の画像を真上ではなく横の 2 方向から当てる" };
        CVar<bool> SurfaceHeightBlend{ "r.Terrain.Surface.HeightBlend", true,
            "2 つの材質の境目を、材質の高さの画像で出っ張った方を先に出して混ぜる" };
        CVar<bool> Grass{ "r.Terrain.Grass", true,
            "材質の草の密度に従って、カメラの近くに草を生やす（メッシュシェーダを使えない GPU では描かない）" };
        CVar<float> GrassDistance{ "r.Terrain.Grass.Distance", 160.0f,
            "草を描くいちばん遠い距離 [m]。段ごとの距離は、遠い段から半分ずつ（160 なら 20・40・80・160）",
            CVarRange{ 2.0f, 320.0f } };
        CVar<int> GrassLevels{ "r.Terrain.Grass.Levels", 4,
            "草の段の数。段ごとに葉の格子の間隔を倍にし、遠くの葉を減らす（1 なら全部を 12.5cm の格子で描く）",
            CVarRange{ 1.0f, 4.0f } };
        CVar<bool> GrassTranslucency{ "r.Terrain.Grass.Translucency", true,
            "草の葉を透けさせる（材質の「透け」の値で、裏から当たる光が葉を抜けて見える）" };
        CVar<float> GrassPushRadius{ "r.Terrain.Grass.PushRadius", 1.5f,
            "カメラの足元のこの半径 [m] の草を外へ押し倒す（0 で押さない。カメラが地面から 3.5m より高いと押さない）",
            CVarRange{ 0.0f, 5.0f } };
        CVar<bool> GrassViewWiden{ "r.Terrain.Grass.ViewWiden", true,
            "横から見て細くなる葉の幅の向きを画面へ向けて太らせる（離れた所の草が透けて見えにくくなる）" };
    }
}
