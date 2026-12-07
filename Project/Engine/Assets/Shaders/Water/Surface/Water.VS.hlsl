#include "Object3dVertex.hlsli"
// Gerstner 波の数式（RTWaterSurfaceCommon / WaterCaustics.PS と共有）
#include "../Common/GerstnerWave.hlsli"

// ===== Gerstner Wave 定数バッファ =====
// WaterShaderResourceBinder が b4 にバインドする。
// C++ 側の対応構造体: WaterConstants（WaterSurfaceTypes.h）
cbuffer WaterConstants : register(b4)
{
    GerstnerWave gWaves[GERSTNER_MAX_WAVE_COUNT]; // 重ね合わせる波（最大 16 本）
    uint gActiveWaveCount; // 実際に評価する波本数
    float gTime; // 経過時間（秒）
    float2 gPadding;
};

// ===== フレーム定数バッファ =====
// VS は海の範囲マップの値（gSeaMap*）を読む。
#include "../Common/WaterFrameConstants.hlsli"
#include "../Common/WaterShoreMesh.hlsli"
#include "../Common/WaterSeaMap.hlsli"
#include "../Common/WaterRippleGrid.hlsli"

// 海の範囲マップ（水深と上の物までの高さ。gSeaMapEnabled = 0 のときは読まない）
Texture2D<float4> gWaterSeaMap : register(t29);
// 水の波紋の面（gRippleEnabled = 0 のときは読まない。Water.PS と同じレジスタ）
Texture2DArray<float4> gWaterRipple : register(t30);

// ===== 水面専用出力構造体 =====
struct WaterVSOutput
{
    float4 position         : SV_POSITION;
    float2 texcoord         : TEXCOORD0;
    // 変位前の静止ワールドXZ。FFT 経路（FFTWater.VS）と PS の入力レイアウトを
    // 揃えるために Gerstner 経路でも出力する（Gerstner は FFT テクスチャを
    // 引かないので値自体は法線計算に使われない）。
    float2 baseWorldXZ      : TEXCOORD1;
    float  waveHeight       : TEXCOORD2; ///< 静止水面からの波の高さ [m]
    float3 normal           : NORMAL0;
    float3 worldPosition    : POSITION0;
    float3 tangent          : TANGENT0;
    float3 bitangent        : BINORMAL0;
    float4 clipPosCurrent   : POSITION2;
    float4 clipPosPrev      : POSITION3;
    // PS の入力レイアウトを FFTWater.VS と揃える（Gerstner 経路は粗い格子だけを描くので常に粗い格子の段）
    nointerpolation float meshLevel : TEXCOORD3;
    // PS の入力レイアウトを FFTWater.VS と揃える（Gerstner 経路は沖から寄せる波を描かないので常に 0）
    float2 shoreWaveSlope : TEXCOORD4;
    // PS の入力レイアウトを FFTWater.VS と揃える（Gerstner 経路は砕けた波の泡を描かないので常に 0）
    float2 shoreBreakFoam : TEXCOORD5;
};

WaterVSOutput main(VertexShaderInput input, uint instanceID : SV_InstanceID)
{
    TransformationMatrix mtx = gInstanceData[instanceID];

    // 岸の細かい格子は FFT 経路だけが描く
    if (IsShoreMeshVertex(input.animData))
    {
        WaterVSOutput culled = (WaterVSOutput)0;
        culled.position = float4(0.0f, 0.0f, -1.0f, 1.0f);
        return culled;
    }

    // ---- 1. ワールド変換 ----
    float4 worldPos4 = mul(input.position, mtx.World);
    float3 worldPos = worldPos4.xyz;
    // 法線・接線の解析偏微分は変位前のワールド静止位置で評価する
    float3 restPos = worldPos;

    // ---- 2. Gerstner Wave 頂点変位（ワールド空間） ----
    // 数式は GerstnerWave.hlsli（RT・コースティクスと共有）を必ず経由する
    float3 totalOffset = float3(0.0f, 0.0f, 0.0f);
    float3 dPdX = float3(1.0f, 0.0f, 0.0f);
    float3 dPdZ = float3(0.0f, 0.0f, 1.0f);
    [unroll]
    for (int i = 0; i < GERSTNER_MAX_WAVE_COUNT; ++i)
    {
        if (i >= gActiveWaveCount)
        {
            break;
        }

        totalOffset += EvaluateGerstnerWaveOffset(gWaves[i], gTime, restPos.xz);
        AccumulateGerstnerWaveDerivatives(gWaves[i], gTime, restPos.xz, dPdX, dPdZ);
    }

    // 海の範囲マップで弱める（粗い格子だけで描くので粗い格子用の値。RT の EvaluateWaterOffsetGerstner と同じ式）
    if (gSeaMapEnabled != 0)
    {
        const float4 seaMapValue = SampleWaterSeaMap(
            gWaterSeaMap, restPos.xz, gSeaMapOriginXZ, gSeaMapTexelsPerMeter, gSeaMapResolution);
        totalOffset *= ComputeWaterSeaMapCascadeWaveScale(seaMapValue, true, gSeaMapDepthOffset, gSeaMapCascadeWaveHeights).x;
    }

    // 描かれる位置の波紋の高さ（粗い格子の間隔で表せる段だけ。RT の EvaluateDrawnSurfaceHeight と同じ式）
    if (gRippleEnabled != 0)
    {
        totalOffset.y += EvaluateRippleVertexHeight(
            gWaterRipple, restPos.xz + totalOffset.xz, max(gMeshCellSizeXZ.x, gMeshCellSizeXZ.y),
            gRippleOriginsXZ01, gRippleOrigin2XZ, gRippleInvSizes, gRippleStrength);
    }

    // 潮の分だけ水面全体を上下させる（静止水面からの波の高さ waveHeight には含めない）
    const float3 tideOffset = float3(0.0f, gTideHeight, 0.0f);
    worldPos += totalOffset + tideOffset;

    // ---- 3. 解析偏微分から接線空間を再構築する ----
    float3 tangent = normalize(dPdX);
    float3 binormal = normalize(dPdZ);
    float3 normal = BuildGerstnerNormal(dPdX, dPdZ);

    // ---- 4. 出力組み立て ----
    WaterVSOutput output;
    output.texcoord = input.texcoord;
    // 変位前の静止位置（Gerstner の偏微分評価に使っているものと同じ）
    output.baseWorldXZ = restPos.xz;
    output.waveHeight = totalOffset.y;

    float4 baseClip = mul(input.position, mtx.WVP);
    // WorldInversTranspose = (World^-1)^T なので transpose すると World^-1 になる
    // スケールが変わっても変位量が増幅されないように正しい逆行列を使用する
    float3x3 invWorld3 = transpose((float3x3) mtx.WorldInversTranspose);
    float3 offsetLS = mul(totalOffset + tideOffset, invWorld3);
    float4 offsetClip = mul(float4(offsetLS, 0.0f), mtx.WVP);
    output.position = baseClip + offsetClip;

    // dPdX/dPdZ から再構成した法線・接線はすでにワールド空間なので
    // ここで再度 World / WorldInversTranspose を掛けるとスケール依存の歪みが発生する。
    output.normal = normal;
    output.tangent = tangent;
    output.bitangent = binormal;

    output.worldPosition = worldPos;
    output.clipPosCurrent = output.position;
    // 前フレーム位置にも同じ変位を載せる（理由は FFTWater.VS.hlsl の同じ箇所を参照）
    float4 basePrevClip = mul(input.position, mtx.PrevWVP);
    float4 offsetPrevClip = mul(float4(offsetLS, 0.0f), mtx.PrevWVP);
    output.clipPosPrev = basePrevClip + offsetPrevClip;
    output.meshLevel = (float)kWaterMeshLevelCoarse;
    output.shoreWaveSlope = float2(0.0f, 0.0f);
    output.shoreBreakFoam = float2(0.0f, 0.0f);

    return output;
}
