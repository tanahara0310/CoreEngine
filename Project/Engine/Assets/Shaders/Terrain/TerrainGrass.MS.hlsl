// 地形の草のメッシュ：区切りの 16 の点の葉を作り、生えた葉だけを詰めて頂点と三角形を出す
#include "TerrainGrass.hlsli"

groupshared GrassBlade sBlades[kGrassBladesPerPatch];
groupshared GrassCurve sCurves[kGrassBladesPerPatch * 2u];   // 前半 = 今のフレーム、後半 = 前のフレーム
groupshared uint sAlive[kGrassBladesPerPatch];
groupshared uint sOrder[kGrassBladesPerPatch];
groupshared uint sBladeCount;

[outputtopology("triangle")]
[numthreads(128, 1, 1)]
void main(
    uint threadIndex : SV_GroupThreadID,
    uint groupIndex : SV_GroupID,
    in payload GrassPayload payload,
    out vertices GrassVertex vertices[kGrassMaxVertices],
    out indices uint3 triangles[kGrassMaxTriangles])
{
    const uint level = payload.level;
    const uint patchIndex = payload.patches[groupIndex];
    const int2 patch = payload.chunk + int2(patchIndex % kGrassChunkPatchSide, patchIndex / kGrassChunkPatchSide);
    const uint segments = GetGrassSegments(level);
    const uint verticesPerBlade = segments * 2u + 1u;
    const uint trianglesPerBlade = segments * 2u - 1u;

    // 前の 16 のスレッドが 1 枚ずつ葉を作る（段の格子の点を、いちばん細かい格子の番号へ直す）
    if (threadIndex < kGrassBladesPerPatch)
    {
        const int2 levelCell = patch * int(kGrassPatchSide) + int2(threadIndex % kGrassPatchSide, threadIndex / kGrassPatchSide);
        GrassBlade blade;
        const bool alive = MakeGrassBlade(levelCell * int(1u << level), level, blade);
        sBlades[threadIndex] = blade;
        sAlive[threadIndex] = alive ? 1u : 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    // 前の 32 のスレッドが、今のフレーム（前半）と前のフレーム（後半）の中心の線を同時に求める
    if (threadIndex < kGrassBladesPerPatch * 2u)
    {
        const uint index = threadIndex % kGrassBladesPerPatch;
        const bool previous = threadIndex >= kGrassBladesPerPatch;
        const GrassBlade blade = sBlades[index];
        sCurves[threadIndex] = GetGrassBladeCurve(blade, previous ? gGrassPrevTime : gGrassTime, previous ? blade.prevPush : blade.push);
    }

    // 生えた葉を前へ詰める
    if (threadIndex < kGrassBladesPerPatch)
    {
        uint before = 0u;
        uint total = 0u;
        [unroll]
        for (uint i = 0; i < kGrassBladesPerPatch; ++i)
        {
            before += i < threadIndex ? sAlive[i] : 0u;
            total += sAlive[i];
        }
        if (sAlive[threadIndex] != 0u)
        {
            sOrder[before] = threadIndex;
        }
        if (threadIndex == 0u)
        {
            sBladeCount = total;
        }
    }
    GroupMemoryBarrierWithGroupSync();

    const uint bladeCount = sBladeCount;
    SetMeshOutputCounts(bladeCount * verticesPerBlade, bladeCount * trianglesPerBlade);

    const float nearDistance = gGrassLevelDistances[0];
    const float farDistance = gGrassLevelDistances[gGrassLevelCount - 1u];
    for (uint v = threadIndex; v < bladeCount * verticesPerBlade; v += 128u)
    {
        const uint bladeIndex = sOrder[v / verticesPerBlade];
        const GrassBlade blade = sBlades[bladeIndex];
        const uint vertex = v % verticesPerBlade;
        const float t = GetGrassVertexT(vertex, segments);
        const float across = vertex >= segments * 2u ? 0.0f : ((vertex & 1u) != 0u ? 1.0f : -1.0f);
        const float3 side = float3(-blade.facing.y, 0.0f, blade.facing.x);

        // 横から見て細くなる葉は、幅の向きを画面の横へ寄せて太らせる（離れるほど強く）
        const float2 toCamera = gCameraPosition.xz - blade.root.xz;
        const float2 view = toCamera / max(sqrt(dot(toCamera, toCamera)), 1e-3f);
        float2 screenSide = float2(-view.y, view.x);
        screenSide *= dot(screenSide, side.xz) < 0.0f ? -1.0f : 1.0f;
        const float edgeOn = abs(dot(side.xz, view));
        const float widen = edgeOn * edgeOn * edgeOn * 0.7f * smoothstep(1.5f, 6.0f, blade.cameraDistance) * gGrassViewWiden;
        const float2 widthDirection = normalize(lerp(side.xz, screenSide, widen));
        const float3 offset = float3(widthDirection.x, 0.0f, widthDirection.y) * (across * GetGrassHalfWidth(blade, t));
        float3 tangent;
        float3 tangentPrev;
        const float3 position = EvaluateGrassCurve(sCurves[bladeIndex], t, tangent) + offset;
        const float3 prevPosition = EvaluateGrassCurve(sCurves[bladeIndex + kGrassBladesPerPatch], t, tangentPrev) + offset;

        // 葉の面の法線は、葉全体で同じ側（カメラ側）へ向けて幅の向きに丸め、遠いほど地面の法線へ寄せる
        const float3 bladeNormal = cross(side, float3(blade.facing.x, 1.0f, blade.facing.y));
        const float faceSign = dot(bladeNormal, gCameraPosition - blade.root) < 0.0f ? -1.0f : 1.0f;
        const float3 faceNormal = normalize(cross(side, normalize(tangent))) * faceSign;
        const float3 roundedNormal = normalize(faceNormal + side * (across * 0.6f));
        const float toGround = lerp(0.45f, 0.85f, saturate(blade.cameraDistance / max(nearDistance, 1e-3f)))
            + 0.1f * saturate((blade.cameraDistance - nearDistance) / max(farDistance - nearDistance, 1e-3f));

        GrassVertex output;
        output.clipCurrent = mul(float4(position, 1.0f), gViewProjection);
        output.clipPrev = mul(float4(prevPosition, 1.0f), gPrevViewProjection);
        output.position = output.clipCurrent;
        const float plumeWeight = GetGrassPlumeWeight(blade, t);
        const float3 color = lerp(lerp(blade.baseColor, blade.tipColor, pow(t, 1.2f)), GetGrassPlumeColor(blade, t), plumeWeight);
        output.normalRoughness = float4(lerp(roundedNormal, blade.groundNormal, toGround), lerp(blade.roughness, 0.95f, plumeWeight));
        output.colorOcclusion = float4(color, lerp(0.5f, 1.0f, t) * blade.occlusion);
        output.bladeData = float4(blade.translucency, across, t, plumeWeight);
        vertices[v] = output;
    }

    for (uint p = threadIndex; p < bladeCount * trianglesPerBlade; p += 128u)
    {
        const uint base = (p / trianglesPerBlade) * verticesPerBlade;
        const uint face = p % trianglesPerBlade;
        uint3 corners;
        if (face == trianglesPerBlade - 1u)
        {
            corners = uint3(segments * 2u - 2u, segments * 2u - 1u, segments * 2u);
        }
        else
        {
            const uint pair = face >> 1;
            corners = (face & 1u) == 0u
                ? uint3(pair * 2u, pair * 2u + 1u, pair * 2u + 2u)
                : uint3(pair * 2u + 1u, pair * 2u + 3u, pair * 2u + 2u);
        }
        triangles[p] = base + corners;
    }
}
