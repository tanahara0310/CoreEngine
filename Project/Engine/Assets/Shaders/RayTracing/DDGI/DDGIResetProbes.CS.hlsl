// ============================================================
// 動く光の照り返し（DDGI）：点の状態を「まだ一度も測っていない」に戻す
// 1 スレッド = 1 点。段ごとに値を残す格子の範囲を受け取り、その外の点のずらした量と測り直した回数を 0 にする
// （回数 0 の点は読む側が数えず、次に測ったときに前の値を読まずに置き換える）。
// 入れ物を動かしたときは新しく入った点だけを戻し、全部を戻すときは残す範囲を空にする。
// ============================================================

#include "../../Include/Lighting/DDGICommon.hlsli"

cbuffer DDGIResetConstants : register(b0)
{
    float4 gKeepMin[kDDGIMaxCascades]; // xyz = 値を残す格子の範囲の下端（今の格子の座標）
    float4 gKeepMax[kDDGIMaxCascades]; // xyz = 値を残す格子の範囲の上端（含まない）
    uint gAtlasWidth;                  // 点の状態の画像の幅（点の数）
    uint gAtlasHeight;                 // 点の状態の画像の高さ（点の数）
    uint gPad0_;
    uint gPad1_;
};

ConstantBuffer<DDGIVolume> gDDGIVolume : register(b1);

RWTexture2D<float4> gDDGIProbeData : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    if (dispatchThreadId.x >= gAtlasWidth || dispatchThreadId.y >= gAtlasHeight)
    {
        return;
    }
    const uint cascade = dispatchThreadId.y / gDDGIVolume.probeCountZ;
    const uint3 storage = uint3(
        dispatchThreadId.x % gDDGIVolume.probeCountX,
        dispatchThreadId.x / gDDGIVolume.probeCountX,
        dispatchThreadId.y % gDDGIVolume.probeCountZ);
    const float3 grid = float3(DDGIGridFromStorage(gDDGIVolume, cascade, storage));
    if (all(grid >= gKeepMin[cascade].xyz) && all(grid < gKeepMax[cascade].xyz))
    {
        return;
    }
    gDDGIProbeData[dispatchThreadId.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
}
