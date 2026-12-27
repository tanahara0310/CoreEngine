#include "../Include/Cloth/ClothSimulation.hlsli"

// フレームの始めに、粒子が付いていく先（骨か持ち主の動きだけで決まる位置）を求める
// 骨で動くモデルの布は、骨で変形した頂点を布ごとに差して求める

[numthreads(kClothGroupSize, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint groupIndex : SV_GroupIndex)
{
    const uint index = GetClothElement(groupId.x, groupIndex);
    if (index == kClothNoElement)
    {
        return;
    }

    const ClothParticle particle = gClothParticles[index];
    const uint flags = gClothInstances[particle.cloth].flags;
    const bool isSkinnedPass = (gClothPass.flags & kClothPassSkinned) != 0;
    if (((flags & kClothInstanceSkinned) != 0) != isSkinnedPass)
    {
        return;
    }

    float3 local = particle.restPosition;
    float3 normal = 0.0f;
    if (isSkinnedPass)
    {
        const ClothMeshVertex source = gClothSourceVertices[particle.modelVertex];
        local = float3(source.posX, source.posY, source.posZ);
        normal = mul((float3x3) gClothInstances[particle.cloth].toLocal, float3(source.nX, source.nY, source.nZ));
        normal /= max(length(normal), 1.0e-12f);
    }

    ClothTarget target;
    target.to = mul(float4(local, 1.0f), gClothInstances[particle.cloth].world).xyz;
    target.from = ((flags & kClothInstanceReset) != 0) ? target.to
        : mul(float4(gClothTargets[index].to, 1.0f), gClothInstances[particle.cloth].carry).xyz;
    target.normal = normal;
    gClothTargets[index] = target;
}
