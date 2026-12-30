// ============================================================
// 大量のライトの照明：光の届いたライトだけで、画面の画素を照らす
// くじの画素が画面より粗いときは、まわりのくじの画素から、同じ面に乗っている物を 1 つ選んで結果を借りる
// （ライトの向きと明るさは、この画素の面で計算し直す）。
// 出力 = 拡散（面の色を掛ける前）と、つや（反射の強さを掛ける前）の 2 枚。
// くじの当たり外れを打ち消す分を足すので、暗い所では負になることもある（重ねて平均すると正しい値になる）。
// a = 前のフレームと重ねるときの重み（0 = ライトを受けない）。遠くの画素で撃った影ほど小さい。
// ============================================================

#include "ManyLightsCommon.hlsli"
#include "ManyLightsSurface.hlsli"

StructuredBuffer<uint> gTiles : register(t9);    // [0] = 数 / [1] から後ろ = ライトの届く升
StructuredBuffer<uint> gSamples : register(t10); // PackLightSample の並び
Texture2D<float4> gDiffuseRest : register(t11);  // くじの当たり外れを打ち消す分（拡散）
Texture2D<float4> gSpecularRest : register(t12); // 同じく、つや
RWTexture2D<float4> gDiffuseOutput : register(u0);
RWTexture2D<float4> gSpecularOutput : register(u1);

/// @brief 同じ面とみなす、面からの高さの差（カメラからの距離に対する割合）
static const float kPlaneTolerance = 0.005f;
/// @brief 同じ面とみなす、法線どうしの内積の下限
static const float kNormalTolerance = 0.5f;

/// @brief くじの画素の結果を、この面で使ってよいか
bool CanBorrow(LitSurface surface, uint2 samplePixel)
{
    if (any(samplePixel >= gSampleSize))
    {
        return false;
    }
    const LightSample first = UnpackLightSample(gSamples[LightSampleOffset(samplePixel)]);
    const uint2 pixel = SampleToScreenPixel(samplePixel, first.pixelOffset);
    if (any(pixel >= uint2(gWidth, gHeight)))
    {
        return false;
    }
    const float ndcDepth = gSceneDepth.Load(int3(pixel, 0));
    const float4 normalRoughness = gNormalRoughness.Load(int3(pixel, 0));
    if (IsBackgroundDepth(ndcDepth) || normalRoughness.a == 0.0f)
    {
        return false;
    }
    const float3 position = ReconstructWorldPosition(ManyLightsPixelToNDC(pixel), ndcDepth, gInvViewProj);
    return abs(dot(position - surface.position, surface.normal)) <= kPlaneTolerance * length(gViewPosition - surface.position)
        && dot(normalize(normalRoughness.rgb * 2.0f - 1.0f), surface.normal) >= kNormalTolerance;
}

/// @brief 影を撃った画素が離れるほど、重ねるときの重みを下げる速さ
static const float kDistanceFalloff = 0.7f;
/// @brief 重ねるときの重みの下限
static const float kMinConfidence = 0.03f;

/// @brief くじの画素が代表にした、画面の画素
uint2 RepresentedPixel(uint2 samplePixel)
{
    return SampleToScreenPixel(samplePixel, UnpackLightSample(gSamples[LightSampleOffset(samplePixel)]).pixelOffset);
}

/// @brief この画素が結果を使う、くじの画素を選ぶ
uint2 ChooseSamplePixel(LitSurface surface, uint2 pixel)
{
    if (gSampleScale == 1u || all(RepresentedPixel(pixel >> 1u) == pixel))
    {
        return pixel / gSampleScale;
    }
    // まわりの 4 つから、近いほど選ばれやすいくじで 1 つ選ぶ。面が違えば残りを順に見る
    const float2 position = (float2(pixel) + 0.5f) * 0.5f - 0.5f;
    const float2 base = floor(position);
    const float2 random = ManyLightsNoise(pixel, kManyLightsShadeSequence);
    const uint2 chosen = uint2(random.x < position.x - base.x ? 1u : 0u, random.y < position.y - base.y ? 1u : 0u);
    for (uint i = 0u; i < 4u; ++i)
    {
        const int2 candidate = int2(base) + int2(chosen ^ uint2(i & 1u, i >> 1u));
        if (all(candidate >= 0) && CanBorrow(surface, uint2(candidate)))
        {
            return uint2(candidate);
        }
    }
    return pixel >> 1u;
}

[numthreads(8, 8, 1)]
void main(uint3 groupId : SV_GroupID, uint3 groupThreadId : SV_GroupThreadID)
{
    uint2 pixel;
    if (!GetLitTilePixel(gTiles, groupId.xy, groupThreadId.xy, pixel))
    {
        return;
    }

    float4 diffuse = 0.0f.xxxx;
    float4 specular = 0.0f.xxxx;
    LitSurface surface;
    if (LoadLitSurface(pixel, surface))
    {
        LightRadiance total = (LightRadiance)0;
        const uint2 samplePixel = ChooseSamplePixel(surface, pixel);
        const uint firstSample = LightSampleOffset(samplePixel);
        for (uint k = 0u; k < gSampleCount; ++k)
        {
            const LightSample sample = UnpackLightSample(gSamples[firstSample + k]);
            if (!sample.valid || !sample.visible)
            {
                continue;
            }
            const LocalLight light = gLocalLights[gLightGridList[sample.listIndex]];
            LocalLightSample arrived;
            if (SampleLocalLight(light, surface.position, kLocalLightMinDistance, arrived))
            {
                const LightRadiance radiance = ShadeLocalLight(surface, light, arrived);
                total.diffuse += radiance.diffuse * sample.weight;
                total.specular += radiance.specular * sample.weight;
            }
        }
        EncodeManyLights(surface, total, diffuse, specular);
        const float2 distance = float2(RepresentedPixel(samplePixel)) - float2(pixel);
        diffuse.a = max(exp(-kDistanceFalloff * dot(distance, distance)), kMinConfidence);
        specular.a = diffuse.a;
        diffuse.rgb = clamp(diffuse.rgb + gDiffuseRest.Load(int3(samplePixel, 0)).rgb, -kMaxManyLights, kMaxManyLights);
        specular.rgb = clamp(specular.rgb + gSpecularRest.Load(int3(samplePixel, 0)).rgb, -kMaxManyLights, kMaxManyLights);
    }
    gDiffuseOutput[pixel] = diffuse;
    gSpecularOutput[pixel] = specular;
}
