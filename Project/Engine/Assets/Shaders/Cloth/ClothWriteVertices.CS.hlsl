#include "../Include/Cloth/ClothSimulation.hlsli"

// 布 1 枚の粒子の形から、描く頂点の位置・法線・接線を書く。布でない頂点は、元の頂点を写す

[numthreads(kClothGroupSize, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint index = dispatchId.x;
    if (index >= gClothPass.count)
    {
        return;
    }

    const ClothVertex vertex = gClothVertices[gClothPass.begin + index];
    ClothMeshVertex output = gClothSourceVertices[vertex.modelVertex];
    if (vertex.particle == kClothNoParticle)
    {
        gClothPreviousPositions[vertex.modelVertex] = float4(output.posX, output.posY, output.posZ, 1.0f);
        gClothOutputVertices[vertex.modelVertex] = output;
        return;
    }

    const ClothParticle particle = gClothParticles[vertex.particle];
    const float4x4 world = gClothInstances[gClothPass.cloth].world;
    const float4x4 toLocal = gClothInstances[gClothPass.cloth].toLocal;

    const float3 position = gClothStart[vertex.particle].xyz;
    const float3 localPosition = mul(float4(position, 1.0f), toLocal).xyz;

    // 粒子の今の枠（まわりの三角形の法線と、となりの粒子への向き）
    const float3 normalSum = SumClothNormals(vertex.particle, particle);
    const float3 normal = normalSum / max(length(normalSum), 1.0e-12f);
    const float3 toNeighbor = gClothStart[particle.frameNeighbor].xyz - position;
    const float3 flat = toNeighbor - normal * dot(toNeighbor, normal);
    const float3 tangent = flat / max(length(flat), 1.0e-12f);
    const float3 bitangent = cross(normal, tangent);

    const float3 worldNormal = tangent * vertex.normal.x + bitangent * vertex.normal.y + normal * vertex.normal.z;
    const float3 worldTangent = tangent * vertex.tangent.x + bitangent * vertex.tangent.y + normal * vertex.tangent.z;
    const float3 localNormal = mul((float3x3) world, worldNormal);
    const float3 localTangent = mul(worldTangent, (float3x3) toLocal);

    const bool isStill = (gClothPass.flags & kClothPassStill) != 0;
    const float3 previous = isStill ? localPosition : gClothPreviousLocals[vertex.particle].xyz;
    gClothPreviousPositions[vertex.modelVertex] = float4(previous, 1.0f);

    output.posX = localPosition.x;
    output.posY = localPosition.y;
    output.posZ = localPosition.z;
    output.posW = 1.0f;
    // 面がつぶれて向きが決まらない頂点は、元の向きのままにする
    const float normalLength = length(localNormal);
    if (normalLength > 1.0e-9f)
    {
        output.nX = localNormal.x / normalLength;
        output.nY = localNormal.y / normalLength;
        output.nZ = localNormal.z / normalLength;
    }
    const float tangentLength = length(localTangent);
    if (tangentLength > 1.0e-9f)
    {
        output.tX = localTangent.x / tangentLength;
        output.tY = localTangent.y / tangentLength;
        output.tZ = localTangent.z / tangentLength;
    }
    gClothOutputVertices[vertex.modelVertex] = output;
}
