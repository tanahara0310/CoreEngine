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
        CVar<int> MaxSpawned{ "r.Decal.MaxSpawned", 256,
            "ゲームの途中でスクリプトから貼れるデカールの数。超えたら、いちばん古い物から消す",
            CVarRange{ 0.0f, 1024.0f } };
        CVar<float> MinPixels{ "r.Decal.MinPixels", 2.0f,
            "画面の上でこの画素数より小さいデカールは描かない。その 2 倍の大きさから、だんだん薄くなる",
            CVarRange{ 0.0f, 32.0f } };
        CVar<bool> DebugTiles{ "r.Decal.DebugTiles", false,
            "画面の 16x16 画素の升ごとに、届いているデカールの枚数を色で見せる（青 1 枚・緑 8 枚・赤 16 枚以上）" };
    }
}
