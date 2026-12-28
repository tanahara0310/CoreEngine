// ============================================================
// デカール：箱の中に入っている面の材質（G バッファ）を書き換える
// 深度から面の位置と向きを求め、届くデカールを下から順に重ねて、最後に 1 回だけ書く。
// 1 枚も当たらなかった画素には書かない。
// ============================================================

#include "../Include/Common/ColorSpace.hlsli"
#include "../Include/Common/DepthReconstruction.hlsli"
#include "../Include/Decal/DecalCommon.hlsli"

Texture2D<float> gSceneDepth : register(t0);
Texture2D<float4> gMotionVector : register(t1);
Texture2D<float4> gNormalRoughness : register(t2);
StructuredBuffer<DecalInstance> gDecals : register(t3);
RWTexture2D<float4> gAlbedoAO : register(u0); // rgb は sRGB の値のまま
RWTexture2D<float4> gEmissiveMetallic : register(u1);

SamplerState gDecalSampler : register(s0);

/// @brief 動く物の印（motionVector.a）がこれ以上なら貼らない
static const float kMovingObjectMark = 0.5f;
/// @brief デカールを受けない印（motionVector.b）がこれ以上なら貼らない
static const float kRejectDecalMark = 0.125f;
/// @brief 面の向きを、深度から求めた向きから G バッファの向きへ移し始める奥行きと、移し終わる奥行き [m]
static const float2 kFaceNormalFade = float2(50.0f, 100.0f);
/// @brief 面をかすめる視線で、絵のにじみの幅を求める式の分母の下限
static const float kMinFacing = 0.01f;

/// @brief 画素に写っている面の、カメラから見た位置
float3 LoadSurfacePosition(int2 pixel, float ndcDepth)
{
    return DecalViewRay(uint2(pixel)) * LinearizeViewDepth(ndcDepth, gProjectionZW);
}

/// @brief 画素から axis の向きへ進んだときの、面の上の移動量
/// @details 前と後ろのうち、隣 2 画素の深度をまっすぐ延ばした値が画素の深度に近い方で測る。
///          平らな面の深度は画面の上でまっすぐ変わるので、隣にある別の面を選ばない
float3 SurfaceStep(int2 pixel, int2 axis, float ndcDepth, float3 position)
{
    const float2 forward = float2(gSceneDepth.Load(int3(pixel + axis, 0)), gSceneDepth.Load(int3(pixel + 2 * axis, 0)));
    const float2 backward = float2(gSceneDepth.Load(int3(pixel - axis, 0)), gSceneDepth.Load(int3(pixel - 2 * axis, 0)));
    const float forwardError = abs(2.0f * forward.x - forward.y - ndcDepth);
    const float backwardError = abs(2.0f * backward.x - backward.y - ndcDepth);
    return forwardError <= backwardError
        ? LoadSurfacePosition(pixel + axis, forward.x) - position
        : position - LoadSurfacePosition(pixel - axis, backward.x);
}

/// @brief 画素に写っている面の、凹凸を含まない向き（カメラの側を向く）
/// @param shadingNormal G バッファの法線
float3 LoadFaceNormal(int2 pixel, float ndcDepth, float3 position, float viewDepth, float3 shadingNormal)
{
    const float weight = saturate((kFaceNormalFade.y - viewDepth) / (kFaceNormalFade.y - kFaceNormalFade.x));
    if (weight <= 0.0f)
    {
        return shadingNormal;
    }
    float3 faceNormal = cross(SurfaceStep(pixel, int2(1, 0), ndcDepth, position),
        SurfaceStep(pixel, int2(0, 1), ndcDepth, position));
    const float length2 = dot(faceNormal, faceNormal);
    if (length2 <= 1.0e-20f)
    {
        return shadingNormal;
    }
    faceNormal *= (dot(faceNormal, position) > 0.0f) ? -rsqrt(length2) : rsqrt(length2);
    return normalize(lerp(shadingNormal, faceNormal, weight));
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint2 pixel = dispatchThreadId.xy;
    if (any(pixel >= uint2(gWidth, gHeight)))
    {
        return;
    }
    const float ndcDepth = gSceneDepth.Load(int3(pixel, 0));
    if (IsBackgroundDepth(ndcDepth))
    {
        return;
    }
    // 照らさない材質（粗さ 0）・透ける面（金属度が負）・動く物・受けない面には貼らない
    const float4 normalRoughness = gNormalRoughness.Load(int3(pixel, 0));
    const float4 emissiveMetallic = gEmissiveMetallic[pixel];
    const float2 marks = gMotionVector.Load(int3(pixel, 0)).ba;
    if (normalRoughness.a == 0.0f || emissiveMetallic.a < 0.0f
        || marks.y >= kMovingObjectMark || marks.x >= kRejectDecalMark)
    {
        return;
    }

    const float3 ray = DecalViewRay(pixel);
    const float viewDepth = LinearizeViewDepth(ndcDepth, gProjectionZW);
    const float3 position = ray * viewDepth;
    const float3 faceNormal = LoadFaceNormal(
        int2(pixel), ndcDepth, position, viewDepth, normalize(normalRoughness.rgb * 2.0f - 1.0f));

    // 右と下へ 1 画素進んだときの、面の上の移動量
    const float facing = min(dot(ray, faceNormal), -kMinFacing);
    const float3 positionDdx = viewDepth * (gRayStepX - ray * (dot(gRayStepX, faceNormal) / facing));
    const float3 positionDdy = viewDepth * (gRayStepY - ray * (dot(gRayStepY, faceNormal) / facing));

    const float4 packedAlbedo = gAlbedoAO[pixel];
    float3 albedo = SRGBToLinear(packedAlbedo.rgb);
    float uncovered = 1.0f; // 貼った色に隠れていない割合
    for (uint i = 0; i < gDecalCount; ++i)
    {
        const DecalInstance decal = gDecals[i];
        const float3 box = DecalBoxPosition(decal, position);
        if (any(abs(box) > 0.5f))
        {
            continue;
        }
        const float fade = decal.opacity * DecalFade(decal, box.z, faceNormal);
        if (fade <= 0.0f)
        {
            continue;
        }

        float4 color = float4(decal.color, fade);
        if (decal.colorTexture != kDecalNoTexture)
        {
            const Texture2D<float4> colorTexture = ResourceDescriptorHeap[NonUniformResourceIndex(decal.colorTexture)];
            const float2 uvDdx = DecalBoxToUV(float2(dot(positionDdx, decal.boxX), dot(positionDdx, decal.boxY)));
            const float2 uvDdy = DecalBoxToUV(float2(dot(positionDdy, decal.boxX), dot(positionDdy, decal.boxY)));
            color *= colorTexture.SampleGrad(gDecalSampler, DecalBoxToUV(box.xy) + 0.5f, uvDdx, uvDdy);
        }
        if (color.a <= 0.0f)
        {
            continue;
        }
        albedo = lerp(albedo, color.rgb, color.a);
        uncovered *= 1.0f - color.a;
    }
    if (uncovered >= 1.0f)
    {
        return;
    }
    gAlbedoAO[pixel] = float4(LinearToSRGB(saturate(albedo)), packedAlbedo.a);
    // 色を貼った所は、下の面の発光も隠れる
    if (any(emissiveMetallic.rgb > 0.0f))
    {
        gEmissiveMetallic[pixel] = float4(emissiveMetallic.rgb * uncovered, emissiveMetallic.a);
    }
}
