// ============================================================
// 動く光の照り返し（DDGI）の点を球で描く（デバッグ表示）
// 1 インスタンス = 1 点。頂点の番号から緯度経度の球を作り、G バッファへアンリットで書く。
// 球の色 = その向きの照り返し（白い紙をその点に置いたときの明るさ）。
// 使わない点は、埋まった点を暗い赤、まわりに面が無い点を小さな灰色で描く。
// gHighlightCount が 0 でなければ、測り直した回数がそれより少ない点を黄色で描く。
// ============================================================

#include "../../Include/Lighting/DDGICommon.hlsli"

cbuffer DDGIProbeDebugConstants : register(b0)
{
    float4x4 gViewProjection;     // 今のフレームのビュー × 投影
    float4x4 gPrevViewProjection; // 前のフレームのビュー × 投影
    float gProbeRadius;           // 球の半径（点の間隔に対する割合）
    uint gProbeCount;             // 描く点の数
    uint gFirstProbe;             // 描く最初の点の通し番号
    float gHighlightCount;        // 測り直した回数がこれより少ない点を黄色で描く（0 = 描かない）
};

ConstantBuffer<DDGIVolume> gDDGIVolume : register(b1);

/// @brief 球の経度の分割数
static const uint kDDGIProbeSphereSlices = 16;
/// @brief 球の緯度の分割数
static const uint kDDGIProbeSphereStacks = 8;
/// @brief 球 1 つの頂点の数
static const uint kDDGIProbeSphereVertexCount = kDDGIProbeSphereSlices * kDDGIProbeSphereStacks * 6;

struct DDGIProbeDebugVertexOutput
{
    float4 position : SV_POSITION;
    float3 normal : NORMAL;
    float4 currentClip : TEXCOORD0;
    float4 previousClip : TEXCOORD1;
    nointerpolation uint2 atlasCoord : TEXCOORD2;
    nointerpolation float updateCount : TEXCOORD3;
    nointerpolation float highlight : TEXCOORD4;
};
