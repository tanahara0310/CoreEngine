// ============================================================
// 岸の格子の外を囲む輪の頂点の変位
// 輪 k の頂点 (i, j) の変位（xyz）と物が起こした波紋の高さ（w）、沖から寄せる波の傾きと峰の頂の泡を、
// 配列のスライス k − 1 のテクセル (i, j) に書き出す。FFTWater.VS は輪の頂点をこの値で動かし、
// RT の水面パスと水面の高さの問い合わせは描かれた水面の高さをこの値の三角形補間で求める。
// ============================================================

#include "../RayTracing/RTWaterSurfaceCommon.hlsli"

Texture2DArray<float4> gRingMeshDisplacementSource : register(t0);
RWTexture2DArray<float4> gRingMeshDisplacementOutput : register(u0);
// xy = 沖から寄せる波の傾き（∂高さ/∂x, ∂高さ/∂z）、z = 峰の頂の泡の被覆率
RWTexture2DArray<float4> gRingMeshSurfaceOutput : register(u1);

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint width;
    uint height;
    uint slices;
    gRingMeshDisplacementOutput.GetDimensions(width, height, slices);
    const uint ring = dispatchThreadId.z + 1u;
    if (any(dispatchThreadId.xy >= uint2(width, height)) || ring > GetSurfaceRingCount()
        || IsWaterMeshRingUnusedVertex(dispatchThreadId.xy))
    {
        return;
    }

    const float2 baseXZ = GetRingMeshVertexBaseXZ(ring, dispatchThreadId.xy);
    float2 shoreWaveSlope;
    float crestFoam;
    gRingMeshDisplacementOutput[dispatchThreadId] = SampleRingMeshVertexDisplacementAndObjectRipple(
        gRingMeshDisplacementSource, ring, baseXZ, shoreWaveSlope, crestFoam);
    gRingMeshSurfaceOutput[dispatchThreadId] = float4(shoreWaveSlope, crestFoam, 0.0f);
}
