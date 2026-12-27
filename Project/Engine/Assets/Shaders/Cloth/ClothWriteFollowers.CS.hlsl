#include "../Include/Cloth/ClothSimulation.hlsli"

// 粗い布の面に付いて行く頂点の、位置・法線・接線を書く

// 3 つの粒子の平らな面から、粒子の法線に沿って丸めた面へ寄せる割合（ClothGpuTypes.h の kFollowerCurve と同じ値）
static const float kClothFollowerCurve = 0.75f;

/// 面の上の点と、そこでの枠（計算の座標）
struct ClothSurfacePoint
{
    float3 position;
    float3 tangent;
    float3 bitangent;
    float3 normal;

    float3 ToWorld(float3 v)
    {
        return tangent * v.x + bitangent * v.y + normal * v.z;
    }
};

/// @brief 頂点が付いている、面の上の点を求める（ClothFollowers.cpp の Evaluate と同じ式）
ClothSurfacePoint EvaluateClothSurface(ClothFollower follower)
{
    const float weights[3] = { 1.0f - follower.weights.x - follower.weights.y, follower.weights.x, follower.weights.y };
    float3 corners[3];
    float3 normals[3];
    float3 flat = 0.0f;
    float3 normalSum = 0.0f;
    [unroll]
    for (uint i = 0; i < 3; ++i)
    {
        corners[i] = gClothStart[follower.particles[i]].xyz;
        normals[i] = gClothNormals[follower.particles[i]].xyz;
        flat += corners[i] * weights[i];
        normalSum += normals[i] * weights[i];
    }

    ClothSurfacePoint result;
    result.position = flat;
    [unroll]
    for (uint k = 0; k < 3; ++k)
    {
        result.position -= normals[k] * (kClothFollowerCurve * weights[k] * dot(flat - corners[k], normals[k]));
    }
    result.normal = normalSum / max(length(normalSum), 1.0e-12f);
    const float3 side = corners[1] - corners[0];
    const float3 along = side - result.normal * dot(side, result.normal);
    result.tangent = along / max(length(along), 1.0e-12f);
    result.bitangent = cross(result.normal, result.tangent);
    return result;
}

[numthreads(kClothGroupSize, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint index = gClothPass.begin + dispatchId.x;
    if (dispatchId.x >= gClothPass.count)
    {
        return;
    }

    const ClothFollower follower = gClothFollowers[index];
    // 骨か持ち主の動きだけで決まる形（骨で動くモデルは、骨の変形が書いた頂点）
    ClothMeshVertex output;
    if ((gClothPass.flags & kClothPassSkinned) != 0)
    {
        output = gClothOutputVertices[follower.modelVertex];
    }
    else
    {
        output = gClothSourceVertices[follower.modelVertex];
    }

    if (follower.follow > 0.0f)
    {
        const float4x4 world = gClothInstances[gClothPass.cloth].world;
        const float4x4 toLocal = gClothInstances[gClothPass.cloth].toLocal;
        const ClothSurfacePoint surface = EvaluateClothSurface(follower);

        const float3 onCloth = mul(float4(surface.position + surface.ToWorld(follower.offset), 1.0f), toLocal).xyz;
        const float3 position = lerp(float3(output.posX, output.posY, output.posZ), onCloth, follower.follow);
        output.posX = position.x;
        output.posY = position.y;
        output.posZ = position.z;

        // 面がつぶれて向きが決まらない頂点は、元の向きのままにする
        const float3 clothNormal = mul((float3x3) world, surface.ToWorld(follower.normal));
        const float clothNormalLength = length(clothNormal);
        if (clothNormalLength > 1.0e-9f)
        {
            const float3 normal =
                lerp(float3(output.nX, output.nY, output.nZ), clothNormal / clothNormalLength, follower.follow);
            const float normalLength = max(length(normal), 1.0e-9f);
            output.nX = normal.x / normalLength;
            output.nY = normal.y / normalLength;
            output.nZ = normal.z / normalLength;
        }
        const float3 clothTangent = mul(surface.ToWorld(follower.tangent), (float3x3) toLocal);
        const float clothTangentLength = length(clothTangent);
        if (clothTangentLength > 1.0e-9f)
        {
            const float3 tangent =
                lerp(float3(output.tX, output.tY, output.tZ), clothTangent / clothTangentLength, follower.follow);
            const float tangentLength = max(length(tangent), 1.0e-9f);
            output.tX = tangent.x / tangentLength;
            output.tY = tangent.y / tangentLength;
            output.tZ = tangent.z / tangentLength;
        }
    }

    const float4 current = float4(output.posX, output.posY, output.posZ, 1.0f);
    const bool isStill = (gClothPass.flags & kClothPassStill) != 0;
    gClothPreviousPositions[follower.modelVertex] = isStill ? current : gClothFollowerPositions[index];
    gClothFollowerPositions[index] = current;
    gClothOutputVertices[follower.modelVertex] = output;
}
