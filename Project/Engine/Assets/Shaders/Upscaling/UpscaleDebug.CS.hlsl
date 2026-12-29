// 超解像に渡す材料を、画面の大きさの絵に色で見せる

cbuffer DebugConstants : register(b0)
{
    uint gMode;            // 1 = 物の動き・2 = 前の絵をずらして重ねた差
    uint gHasPrevious;     // 0 = 前の絵が無い
    float2 gJitterDeltaUV; // 今フレームと前フレームの、描く位置のずらしの差（UV）
};

Texture2D<float4> gColor : register(t0);         // 今の絵（描く大きさ）
Texture2D<float4> gPreviousColor : register(t1); // 前フレームの絵（描く大きさ）
Texture2D<float2> gMotion : register(t2);
RWTexture2D<float4> gOutput : register(u0);
SamplerState gLinearClamp : register(s0);

static const float kFullMotionPixels = 32.0f; // この動き [画素] でいちばん明るくする
static const float kDifferenceScale = 4.0f;

/// @brief 色相（0〜1）を色にする
float3 HueToColor(float hue)
{
    return saturate(abs(frac(hue + float3(0.0f, 2.0f / 3.0f, 1.0f / 3.0f)) * 6.0f - 3.0f) - 1.0f);
}

/// @brief 明るさを 0〜1 に縮める
float3 Compress(float3 color)
{
    return max(color, 0.0f) / (1.0f + max(color, 0.0f));
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint2 outputSize;
    gOutput.GetDimensions(outputSize.x, outputSize.y);
    const uint2 pixel = dispatchThreadId.xy;
    if (any(pixel >= outputSize))
    {
        return;
    }
    uint2 sourceSize;
    gColor.GetDimensions(sourceSize.x, sourceSize.y);
    const uint2 source = min(pixel * sourceSize / outputSize, sourceSize - 1u);
    const float2 motion = gMotion.Load(int3(source, 0));

    float3 color = 0.0f;
    if (gMode == 1u)
    {
        const float2 pixels = motion * float2(sourceSize);
        const float amount = saturate(length(pixels) / kFullMotionPixels);
        color = amount > 0.0f ? HueToColor(atan2(pixels.y, pixels.x) / 6.2831853f + 0.5f) * sqrt(amount) : 0.0f;
    }
    else if (gHasPrevious != 0u)
    {
        const float2 previousUV = (float2(source) + 0.5f) / float2(sourceSize) + motion + gJitterDeltaUV;
        if (all(previousUV >= 0.0f) && all(previousUV <= 1.0f))
        {
            const float3 current = Compress(gColor.Load(int3(source, 0)).rgb);
            const float3 previous = Compress(gPreviousColor.SampleLevel(gLinearClamp, previousUV, 0.0f).rgb);
            color = abs(current - previous) * kDifferenceScale;
        }
    }
    gOutput[pixel] = float4(color, 1.0f);
}
