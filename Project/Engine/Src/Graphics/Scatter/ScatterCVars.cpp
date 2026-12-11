#include "pch.h"
#include "ScatterCVars.h"

namespace CoreEngine
{
    namespace ScatterCVars
    {
        CVar<bool> Enabled{ "r.Scatter.Enabled", true,
            "大量配置（地形の上に数多く置いた岩や木）を描く" };
        CVar<int> MaxVisible{ "r.Scatter.MaxVisible", 65536,
            "大量配置 1 つで 1 回に描ける数の上限（1 個に行列 256 バイトを置く）。超えた分は描かない",
            CVarRange{ 1024.0f, 1048576.0f } };
        CVar<float> DistanceScale{ "r.Scatter.DistanceScale", 1.0f,
            "大量配置の描く距離の倍率（画面の大きさの下限はこの倍率で割る）。小さくすると遠くを早く消して軽くなる",
            CVarRange{ 0.1f, 10.0f } };
        CVar<float> RayTracingDistance{ "r.Scatter.RT.Distance", 150.0f,
            "大量配置の個体をレイトレーシング（影・映り込み）へ載せる、カメラからの距離 [m]。0 なら載せない",
            CVarRange{ 0.0f, 2000.0f } };
        CVar<bool> ClearGrass{ "r.Scatter.ClearGrass", true,
            "大量配置の種類の「下の草を刈る」で、同じオブジェクトの地形の草を刈る（off なら刈らない）" };
    }
}
