// 超解像に渡す、画素ごとの動きを書く
//
// 出力: 前フレームで映っていた位置 - 今の位置（UV の差。描く位置のずらしは除いてある）
//       と、今フレームの露出の倍率（1 画素の絵）
//   物が映る画素は G-Buffer の動き、何も無い所（空）はカメラの動きから求める。

#include "../Include/Common/DepthReconstruction.hlsli"

cbuffer MotionConstants : register(b0)
{
    float4x4 gBackgroundToPrevious; // 限りなく遠い所の、今の NDC → 前フレームのクリップ座標（z に w が入る）
    float2 gJitterDelta;    // 今フレームと前フレームの、描く位置のずらしの差（NDC）
    float gExposureScale;   // 今フレームの露出の倍率
    float gPad0_;
};

Texture2D<float> gSceneDepth : register(t0);
Texture2D<float4> gMotionVector : register(t1); // rg = NDC の差（今 - 前・ずらし込み）、b = 水面の印
RWTexture2D<float2> gOutput : register(u0);
RWTexture2D<float> gExposure : register(u1);

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint2 size;
    gOutput.GetDimensions(size.x, size.y);
    const uint2 pixel = dispatchThreadId.xy;
    if (any(pixel >= size))
    {
        return;
    }

    if (all(pixel == 0u))
    {
        gExposure[pixel] = gExposureScale;
    }

    const float4 packed = gMotionVector.Load(int3(pixel, 0));
    float2 motion = packed.xy;
    if (packed.z <= 0.5f && IsBackgroundDepth(gSceneDepth.Load(int3(pixel, 0))))
    {
        const float2 ndc = ScreenUVToNDC((float2(pixel) + 0.5f) / float2(size));
        const float3 prevClip = mul(float4(ndc, 1.0f, 0.0f), gBackgroundToPrevious).xyz;
        motion = prevClip.z > 1.0e-6f ? ndc - prevClip.xy / prevClip.z : gJitterDelta;
    }
    motion -= gJitterDelta;
    // NDC の y は画面の y と逆向き
    gOutput[pixel] = motion * float2(-0.5f, 0.5f);
}
