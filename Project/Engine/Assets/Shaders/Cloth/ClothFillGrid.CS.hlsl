#include "../Include/Cloth/ClothNeighbors.hlsli"

// 粒子を格子のマスに入れる。同じマスの粒子は、ClothGridNode::next でつなぐ

[numthreads(kClothGroupSize, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint groupIndex : SV_GroupIndex)
{
    const uint index = GetClothElement(groupId.x, groupIndex);
    if (index == kClothNoElement)
    {
        return;
    }
    ClothGridNode node;
    node.position = gClothStart[index].xyz + gClothInstances[gClothParticles[index].cloth].origin;
    node.velocity = gClothVelocities[index].xyz;
    node.radius = gClothParticles[index].radius;
    InterlockedExchange(gClothGridHeads[HashClothCell(GetClothCell(node.position))], index, node.next);
    gClothGridNodes[index] = node;
}
