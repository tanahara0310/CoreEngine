// ============================================================
// 動く光の照り返し（DDGI）：画面の画素ごとに点の照り返しを読み、画面の画像へ書く
// 1 スレッド = 画像の 1 画素。画像は画面と同じか縦横半分で、半分のときは受け持つ 2×2 の画素の 1 つで読む。
// 深度と法線から面の位置と向きを戻し、DDGISampling.hlsli で段を重ねて読む。
// 点から見た距離の揺れが大きく、壁の向こうか言い切れない点は、点を小さな円とみなし、
// 読む位置から円のまわりの 4 点へレイを撃って見える割合を決める（影の境がやわらかくなる）。
// 出力 = (照り返し（強さを掛ける前）, 使った割合)。背景は 0。
// 表示 2 では rgb に段ごとの割合を書く。
// ============================================================

#include "../../Include/Common/DepthReconstruction.hlsli"
#include "../../Include/Common/Sampling.hlsli"
#include "../../Include/RayTracing/RTTrace.hlsli"
#include "../../Water/Common/WaterRTResolution.hlsli"

cbuffer DDGIScreenConstants : register(b0)
{
    float4x4 gInvViewProj;       // View * Projection の逆行列（深度からワールド座標を戻す）
    float3 gViewPosition;        // カメラの位置
    uint gWidth;                 // 画像の幅
    uint gHeight;                // 画像の高さ
    uint gVisibilityRays;        // 1 = 壁の向こうか言い切れない点をレイで確かめる
    uint gDebugView;             // 2 = rgb に段ごとの割合を書く
    uint gHitInstanceTableIndex; // 材質の表（kRTHitNoTexture = アルファを調べず、どの物も不透明として当てる）
    uint gHitSubMeshTableIndex;
    uint gFullWidth;             // 画面の幅
    uint gFullHeight;            // 画面の高さ
    uint gTraceScale;            // 画像の 1 画素が受け持つ画面の画素の 1 辺の数（1 か 2）
};

RaytracingAccelerationStructure gScene : register(t0);
Texture2D<float> gSceneDepth : register(t1);
Texture2D<float4> gNormalRoughness : register(t2);

/// @brief 見える割合を測るレイの本数
static const uint kVisibilityRayCount = 4;
/// @brief レイを向ける、点を囲む円の上の位置（円の半径を 1 とした向きに垂直な面の座標）
static const float2 kVisibilityRayOffsets[kVisibilityRayCount] = {
    float2(0.7071f, 0.7071f), float2(-0.7071f, 0.7071f), float2(-0.7071f, -0.7071f), float2(0.7071f, -0.7071f)
};

/// @brief to を中心とする半径 radius の円のうち、from から見える割合（0〜1 / 負 = 撃たない）
/// @details 円は from から to への向きに垂直に置く。レイは円の手前 radius で止め、点のそばの面に当てない。
///          当てるのは形の決まった不透明な物（壁・床・建物・地形）だけで、揺れる植物と大量配置の個体は通り抜ける
float DDGIProbeVisibility(float3 from, float3 to, float radius)
{
    if (gVisibilityRays == 0)
    {
        return -1.0f;
    }
    const float3 delta = to - from;
    const float length2 = dot(delta, delta);
    if (length2 <= radius * radius)
    {
        return 1.0f;
    }
    float3 tangent;
    float3 bitangent;
    BuildOrthonormalBasis(delta * rsqrt(length2), tangent, bitangent);
    const RTSceneTables tables = MakeRTSceneTables(gHitInstanceTableIndex, gHitSubMeshTableIndex);
    float visible = 0.0f;
    [loop]
    for (uint i = 0; i < kVisibilityRayCount; ++i)
    {
        const float2 offset = kVisibilityRayOffsets[i] * radius;
        const float3 toTarget = delta + tangent * offset.x + bitangent * offset.y;
        const float targetDistance = length(toTarget);
        RayDesc ray;
        ray.Origin = from;
        ray.Direction = toTarget / targetDistance;
        ray.TMin = 0.0f;
        ray.TMax = max(targetDistance - radius, 0.0f);
        visible += TraceRTOcclusion(
            gScene, tables, ray, kRTInstanceMaskStaticSolid | kRTInstanceMaskMovingSolid, 0.0f, 0.0f) ? 0.0f : 1.0f;
    }
    return visible / float(kVisibilityRayCount);
}

#define DDGI_VISIBILITY_RAYS
#include "../../Include/Lighting/DDGISampling.hlsli"

ConstantBuffer<DDGIVolume> gDDGIVolume : register(b1);
Texture2D<float4> gDDGIIrradiance : register(t3);
Texture2D<float2> gDDGIDistance : register(t4);
Texture2D<float4> gDDGIProbeData : register(t5);
RWTexture2D<float4> gDDGIScreen : register(u0);
SamplerState gDDGISampler : register(s0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchThreadId.xy;
    if (any(pixel >= uint2(gWidth, gHeight)))
    {
        return;
    }

    const uint2 fullSize = uint2(gFullWidth, gFullHeight);
    const uint2 fullPixel = WaterRTTraceToFullPixel(pixel, gTraceScale, fullSize);
    const float ndcDepth = gSceneDepth.Load(int3(fullPixel, 0));
    if (IsBackgroundDepth(ndcDepth))
    {
        gDDGIScreen[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const float2 screenUV = (float2(fullPixel) + 0.5f) / float2(fullSize);
    const float3 worldPos = ReconstructWorldPosition(ScreenUVToNDC(screenUV), ndcDepth, gInvViewProj);
    const float3 N = normalize(gNormalRoughness.Load(int3(fullPixel, 0)).rgb * 2.0f - 1.0f);
    const float3 V = normalize(gViewPosition - worldPos);

    float3 cascadeWeights;
    const float4 ddgi = DDGISampleIrradianceCascades(gDDGIVolume, gDDGIIrradiance, gDDGIDistance, gDDGIProbeData,
        gDDGISampler, worldPos, N, V, cascadeWeights);
    gDDGIScreen[pixel] = (gDebugView == 2) ? float4(cascadeWeights, ddgi.a) : ddgi;
}
