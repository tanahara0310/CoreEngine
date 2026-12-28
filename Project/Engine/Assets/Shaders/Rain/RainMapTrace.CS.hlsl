// ============================================================
// 雨の地図 1：雨の筋に沿って上からレイを撃ち、いちばん上の面の高さを測る
// ============================================================

#include "../Include/Rain/RainMapUpdate.hlsli"

RaytracingAccelerationStructure gScene : register(t0);
RWStructuredBuffer<float> gHeights : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const int2 texel = RainTileOrigin(dispatchThreadId.z) + int2(dispatchThreadId.xy) - (int)kRainMapTileMargin;
    const float2 column = (float2(texel) + 0.5f) / kRainMapTexelsPerMeter;
    const float2 top = column + gRainSlope * gRayTopHeight;

    RayDesc ray;
    ray.Origin = float3(top.x, gRayTopHeight, top.y);
    ray.Direction = gRainDirection;
    ray.TMin = 0.0f;
    ray.TMax = gRayLength;
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    query.TraceRayInline(gScene, RAY_FLAG_NONE, gInstanceMask, ray);
    query.Proceed();

    gHeights[RainWorkIndex(dispatchThreadId.z, dispatchThreadId.xy)] =
        query.CommittedStatus() == COMMITTED_TRIANGLE_HIT
        ? gRayTopHeight + gRainDirection.y * query.CommittedRayT()
        : kRainMapNoSurface;
}
