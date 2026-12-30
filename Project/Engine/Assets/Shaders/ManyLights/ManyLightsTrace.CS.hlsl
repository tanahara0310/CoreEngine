// ============================================================
// 大量のライトの照明：選んだライトへ影のレイを撃つ
// 1 スレッド = 一覧のレイ 1 本。何にも当たらなければ、光が届いた印を付ける。
// ============================================================

#include "ManyLightsCommon.hlsli"
#include "../Include/Lighting/LightStructures.hlsli"
#include "ManyLightsShadowRay.hlsli"

RaytracingAccelerationStructure gScene : register(t0);
Texture2D<float> gSceneDepth : register(t1);
Texture2D<float4> gNormalRoughness : register(t2);
StructuredBuffer<LocalLight> gLocalLights : register(t3);
StructuredBuffer<uint> gLightGridList : register(t4);
StructuredBuffer<uint> gRays : register(t5); // [0] = 数 / [1] から後ろ = 影のレイ
RWStructuredBuffer<uint> gSamples : register(u0);

[numthreads(kManyLightsRaysPerGroup, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint groupIndex : SV_GroupIndex)
{
    const uint index = (groupId.y * kManyLightsGroupsPerRow + groupId.x) * kManyLightsRaysPerGroup + groupIndex;
    if (index >= gRays[0])
    {
        return;
    }
    uint2 samplePixel;
    uint sampleIndex;
    UnpackShadowRay(gRays[1u + index], samplePixel, sampleIndex);
    RTRecordBeginPixel(samplePixel, gSampleScale);
    const uint slot = LightSampleOffset(samplePixel) + sampleIndex;
    const LightSample sample = UnpackLightSample(gSamples[slot]);
    const uint2 pixel = SampleToScreenPixel(samplePixel, sample.pixelOffset);

    const float3 normal = normalize(gNormalRoughness.Load(int3(pixel, 0)).rgb * 2.0f - 1.0f);
    const ShadowReceiver receiver = LoadShadowReceiver(gSceneDepth, pixel, normal);
    // 本数ごとに違う点を選ぶ（画素の並びは同じまま、列だけを変える）
    const float2 random = ManyLightsNoise(samplePixel, kManyLightsRaySequence + sampleIndex * 7919u);
    const RTSceneTables tables = MakeRTSceneTables(gHitInstanceTableIndex, gHitSubMeshTableIndex);
    if (IsLightVisible(gScene, tables, receiver, gLocalLights[gLightGridList[sample.listIndex]], random))
    {
        gSamples[slot] |= kLightSampleVisibleBit;
    }
}
