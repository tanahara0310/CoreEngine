// ============================================================
// 物の映り込み：濡れ跡のある面の粗さを下げる
// 出力 = gNormalRoughness と同じ並び（濡れた画素の粗さだけが変わる）。濡れ跡のあるシーンだけで動く。
// ============================================================

#include "../Include/Lighting/WetSurface.hlsli"
#include "../Include/RayTracing/RTReflectionCommon.hlsli"

ConstantBuffer<WetSurfaceConstants> gWetSurface : register(b1);
Texture2D<float> gSceneDepth : register(t0);
Texture2D<float4> gNormalRoughness : register(t1);
Texture2D<float4> gGBufferMotion : register(t2); // a = 1 は動く物
Texture2D<float4> gSwashWetness : register(t3);
SamplerState gSampler : register(s0);
RWTexture2D<float4> gWetNormalRoughness : register(u0);

#include "../Include/Lighting/WetSurfacePixel.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchThreadId.xy;
    if (any(pixel >= uint2(gWidth, gHeight)))
    {
        return;
    }
    float4 normalRoughness = gNormalRoughness.Load(int3(pixel, 0));
    const float ndcDepth = gSceneDepth.Load(int3(pixel, 0));
    // 背景・ライティングしない材質（粗さ 0 の印）・動く物・水の中の面は変えない
    if (!IsBackgroundDepth(ndcDepth) && normalRoughness.a > 0.0f && gGBufferMotion.Load(int3(pixel, 0)).a < 0.5f)
    {
        const float3 position = PositionOnRay(pixel, ndcDepth);
        if (!IsUnderwater(position))
        {
            normalRoughness.a = ApplyWetRoughness(normalRoughness.a, SamplePixelWetness(position).y);
        }
    }
    gWetNormalRoughness[pixel] = normalRoughness;
}
