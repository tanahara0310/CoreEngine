#ifndef DDGI_UPDATE_HLSLI
#define DDGI_UPDATE_HLSLI

// ============================================================
// 動く光の照り返し（DDGI）：点を測る段（判定・測る・混ぜる・距離の表）が共有する定数
// このフレームに測る点は段ごとに続いた番号で、slot は段 0 → 段 1 → 段 2 の順に割り振る。
// ============================================================

#include "../../Include/Lighting/DDGICommon.hlsli"

cbuffer DDGIUpdateConstants : register(b0)
{
    float4x4 gRayRotation;     // このフレームのレイの向きの回し方
    uint4 gCascadeUpdateStart; // xyz = 段ごとに、このフレームに測る最初の点（段の中の番号）
    uint4 gCascadeUpdateEnd;   // xyz = 段ごとの受け持ちの slot の終わり（含まない。段 0 から足した数）
    uint gUpdateCount;         // このフレームに測る点の数（全段）
    float gHysteresis;         // 前の値を残す割合
    float gMaxRayDistance;     // レイの長さ [m]
    float gBackfaceRatio;      // 裏に当たったレイがこの割合を超えた点は物に埋まっているとみなす
    float gSkyMip;             // 空へ抜けたレイが読む空のキューブマップのミップ
    float gMinSurfaceRatio;    // 点を面から離す距離（点の間隔に対する割合）
    uint gRelocation;          // 1 = 点をずらす / 0 = 格子の位置に置く
    uint gClassification;      // 1 = 使わない点を決める / 0 = 全部の点を使う
    float gChangeThreshold;    // 画素ごとの最近の平均と前の値の差の和が、明るさの和のこの割合を超えた点は大きく変わったとみなす（0 = 見ない）
    float gChangeHysteresis;   // 大きく変わった点と、最近の平均で前の値を残す割合
    uint gRandomSeed;          // 半精度へ書く値を確率で丸める乱数の種（回ごとに変わる）
    uint gPad1_;
};

/// @brief このフレームに測る slot 番目の点の段と置き場
void DDGIUpdateProbe(DDGIVolume volume, uint slot, out uint cascade, out uint3 storage)
{
    cascade = uint(slot >= gCascadeUpdateEnd.x) + uint(slot >= gCascadeUpdateEnd.y);
    const uint firstSlot = (cascade == 0u) ? 0u : ((cascade == 1u) ? gCascadeUpdateEnd.x : gCascadeUpdateEnd.y);
    const uint start = (cascade == 0u) ? gCascadeUpdateStart.x
        : ((cascade == 1u) ? gCascadeUpdateStart.y : gCascadeUpdateStart.z);
    storage = DDGIStorageFromLocalIndex(volume, (start + slot - firstSlot) % DDGIProbesPerCascade(volume));
}

#endif // DDGI_UPDATE_HLSLI
