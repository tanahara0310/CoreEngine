// ============================================================
// 動く光の照り返し（DDGI）：点の置き場所と、点を使うかどうかを決める
// 1 グループ = 1 点・1 スレッド = 決まった向きの 1 本のレイ（向きは回さない）。
// レイの始点を向きと逆へ少し下げ、面にちょうど乗った点でも、面へ向かうレイは表に、面から離れるレイは裏に当てる。
// 面の裏に当たったレイが多い点は物に埋まっているとみなし、いちばん近い裏の面を抜けた外へずらす。
// 抜ける向きは、いちばん近い裏の面と同じくらい近い裏の面へ向かうレイの向きの平均にする。
// 面に近すぎる点は近い面から押し離し、近くに面が無くなった点は格子の位置へ戻す。ずらす量は点の間隔の 45% まで。
// 埋まった点と、まわりの格子の箱（各軸に点の間隔 1 つ分）の中に面が無い点は使わない
// （測る段と混ぜる段は飛ばし、読む側も数えない）。使わない点がまた使う点に戻ったら、測り直した回数を 0 から数える。
// ============================================================

#include "../../Include/RayTracing/RTHitShading.hlsli"
#include "../../Include/RayTracing/RTTrace.hlsli"
#include "DDGIUpdate.hlsli"

ConstantBuffer<DDGIVolume> gDDGIVolume : register(b1);

RaytracingAccelerationStructure gScene : register(t0);
RWTexture2D<float4> gDDGIProbeData : register(u0);

/// @brief レイの始点を向きと逆へ下げる量（点の間隔に対する割合）
static const float kDDGIStateRayOriginBack = 1.0e-3f;
/// @brief 抜ける向きの平均に入れる裏の面の、いちばん近い裏の面との距離の差（面から離す距離に対する割合）
static const float kDDGIEscapeTieRatio = 0.5f;
/// @brief 点から当たった所までの距離の下限 [m]（裏に当たったレイの距離を必ず負にする）
static const float kDDGIStateMinHitDistance = 1.0e-6f;

/// @brief レイが当たった距離（裏に当たったら負・何にも当たらなければ測る範囲）
groupshared float sRayDistances[kDDGIStateRayCount];

[numthreads(kDDGIStateRayCount, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint groupIndex : SV_GroupIndex)
{
    const uint slot = groupId.x;
    if (slot >= gUpdateCount)
    {
        return;
    }

    uint cascade;
    uint3 storage;
    DDGIUpdateProbe(gDDGIVolume, slot, cascade, storage);
    const uint2 atlasCoord = DDGIProbeAtlasCoord(gDDGIVolume, cascade, storage);
    const float4 probeData = gDDGIProbeData[atlasCoord];
    const float spacing = gDDGIVolume.cascadeOriginSpacing[cascade].w;
    const float3 gridPosition = DDGIGridPosition(gDDGIVolume, cascade, DDGIGridFromStorage(gDDGIVolume, cascade, storage));
    const float3 offset = (gRelocation != 0) ? probeData.xyz : float3(0.0f, 0.0f, 0.0f);
    const float range = DDGIDistanceRange(gDDGIVolume, cascade);

    // 決まった向きのレイを 1 本撃つ（アルファで抜く薄い物は、裏からでも表として数える）
    const float originBack = kDDGIStateRayOriginBack * spacing;
    RayDesc ray;
    ray.Direction = DDGISphericalFibonacci(groupIndex, kDDGIStateRayCount);
    ray.Origin = gridPosition + offset - ray.Direction * originBack;
    ray.TMin = 0.0f;
    ray.TMax = range + originBack;
    const float coneSpread = sqrt(12.566370614f / float(kDDGIStateRayCount));
    const RTTraceHit hit = TraceRTClosestHit(
        gScene, GetHitShadingTables(), ray, kRTInstanceMaskReflected, 0.0f, coneSpread);
    float rayDistance = range;
    if (hit.hit)
    {
        const bool front = hit.frontFace || IsRTHitAlphaTested(GetHitShadingTables(), hit.primitive);
        const float distanceFromProbe = max(hit.hitT - originBack, kDDGIStateMinHitDistance);
        rayDistance = front ? distanceFromProbe : -distanceFromProbe;
    }
    sRayDistances[groupIndex] = rayDistance;
    GroupMemoryBarrierWithGroupSync();
    if (groupIndex != 0)
    {
        return;
    }

    // 32 本の結果をまとめる
    const float minSurface = gMinSurfaceRatio * spacing;
    uint backfaces = 0;
    float closestBackface = range;
    float3 closestBackfaceDirection = float3(0.0f, 0.0f, 0.0f);
    float nearest = range;
    float3 push = float3(0.0f, 0.0f, 0.0f);
    uint pushCount = 0;
    bool surfaceNearby = false;
    for (uint i = 0; i < kDDGIStateRayCount; ++i)
    {
        const float distanceSigned = sRayDistances[i];
        const float distanceAbs = abs(distanceSigned);
        const float3 direction = DDGISphericalFibonacci(i, kDDGIStateRayCount);
        nearest = min(nearest, distanceAbs);
        if (distanceSigned < 0.0f)
        {
            ++backfaces;
            if (distanceAbs < closestBackface)
            {
                closestBackface = distanceAbs;
                closestBackfaceDirection = direction;
            }
        }
        else if (distanceSigned < range)
        {
            if (distanceSigned < minSurface)
            {
                push -= direction * (minSurface - distanceSigned);
                ++pushCount;
            }
            // 当たった所が格子の位置のまわりの箱の中にあれば、この点を読む面がある
            surfaceNearby = surfaceNearby || all(abs(offset + direction * distanceSigned) <= spacing);
        }
    }
    const bool buried = float(backfaces) > gBackfaceRatio * float(kDDGIStateRayCount);

    // 置き場所を決める
    float3 newOffset = offset;
    bool escaped = false;
    if (gRelocation != 0)
    {
        const float maxOffset = kDDGIMaxProbeOffset * spacing;
        if (buried)
        {
            // いちばん近い裏の面を抜けて、面から離す距離だけ外へ出す（上限を超えるなら動かさない）。
            // 向きは近い裏の面へ向かうレイの平均にし、平均が定まらなければいちばん近いレイの向きにする
            const float tieDistance = closestBackface + kDDGIEscapeTieRatio * minSurface;
            float3 escapeSum = float3(0.0f, 0.0f, 0.0f);
            for (uint j = 0; j < kDDGIStateRayCount; ++j)
            {
                const float distanceSigned = sRayDistances[j];
                if (distanceSigned < 0.0f && -distanceSigned <= tieDistance)
                {
                    escapeSum += DDGISphericalFibonacci(j, kDDGIStateRayCount);
                }
            }
            const float escapeLength = length(escapeSum);
            const float3 escapeDirection =
                (escapeLength > 1.0e-3f) ? escapeSum / escapeLength : closestBackfaceDirection;
            const float3 outside = offset + escapeDirection * (closestBackface + minSurface);
            if (dot(outside, outside) <= maxOffset * maxOffset)
            {
                newOffset = outside;
                escaped = true;
            }
        }
        else if (pushCount > 0)
        {
            // 近すぎる面から押し離す（向かい合う面の押しは打ち消し合う）
            newOffset = offset + push / float(pushCount);
        }
        else
        {
            // 近すぎる面が無ければ、どの面にも近づきすぎない分だけ格子の位置へ戻す
            const float offsetLength = length(offset);
            const float back = min(max(nearest - minSurface, 0.0f), offsetLength);
            newOffset = (offsetLength > 0.0f) ? offset * (1.0f - back / offsetLength) : offset;
        }
        const float newLength = length(newOffset);
        if (newLength > maxOffset)
        {
            newOffset *= maxOffset / newLength;
        }
    }

    // 使うかどうかを決める（外へ出したばかりの点は、出た先から測った結果で次に決める）
    float state = max(probeData.w, 0.0f);
    if (gClassification != 0)
    {
        if (buried || escaped)
        {
            state = kDDGIProbeStateBuried;
        }
        else if (!surfaceNearby)
        {
            state = kDDGIProbeStateEmpty;
        }
    }
    gDDGIProbeData[atlasCoord] = float4(newOffset, state);
}
