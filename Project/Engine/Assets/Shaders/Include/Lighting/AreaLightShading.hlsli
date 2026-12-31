#ifndef AREA_LIGHT_SHADING_HLSLI
#define AREA_LIGHT_SHADING_HLSLI

// ============================================================
// 大きさのある光源（球・発光面・管）が面を照らす明るさ
// 球のつや  ：つやの分布を、光源の見かけの円の上で足した閉じた式
// 発光面    ：つやの分布を余弦の分布へ直す行列を表から引き、変形した四角形を余弦で積分する
//             （Linearly Transformed Cosines。表は Project/Tools/AreaLightTables で計算する）
// ============================================================

#include "../PBR/PBR.hlsli"
#include "LocalLightSample.hlsli"

/// @brief 発光面の照明に使う表（番号はヒープ内のインデックス）
struct AreaLightTables
{
    uint matrixIndex;
    uint amplitudeIndex;
};

/// @brief 表の 1 辺の大きさ
static const float kAreaLightTableSize = 64.0f;
/// @brief 表を引く粗さの下限
static const float kAreaLightMinRoughness = 0.03f;
/// @brief 貼る絵をぼかす広さ（x = 面までの距離の 2 乗、y = 光が集まる所までの距離の 2 乗に掛ける割合）
static const float2 kAreaLightTextureSpread = float2(0.7f, 0.3f);
/// @brief 貼る絵をぼかす広さの上限（絵の幅を 1 としたときの広さの逆数）
static const float kAreaLightTextureLimit = 4.2f;
/// @brief ぼかす広さに対する、引く段の 1 画素の広さ
static const float kAreaLightTextureTexel = 2.4f;

float4 SampleAreaLightTable(uint tableIndex, SamplerState linearClamp, float2 coord)
{
    Texture2D<float4> table = ResourceDescriptorHeap[tableIndex];
    return table.SampleLevel(linearClamp, saturate(coord) * ((kAreaLightTableSize - 1.0f) / kAreaLightTableSize)
        + 0.5f / kAreaLightTableSize, 0.0f);
}

/// @brief 光る球が面の地平線に半分隠れるときの、法線と光の向きの内積
/// @param sinAngle 球の見かけの半径の sin
float SphereHorizonCosine(float NdotL, float sinAngle)
{
    if (abs(NdotL) >= sinAngle)
    {
        return max(NdotL, 0.0f);
    }
    const float raised = NdotL + sinAngle;
    return raised * raised / (4.0f * sinAngle);
}

/// @brief GGX の分布を、半径 radius の円の上で平均した値
/// @param distance2 分布の真ん中から円の真ん中までの距離の 2 乗（法線からの傾きの tan の平面）
/// @param NdotH     円の真ん中での、法線とハーフベクトルの内積
float AverageGGXOverDisk(float alpha2, float radius2, float distance2, float NdotH)
{
    const float m = alpha2 + distance2 - radius2;
    const float product = 4.0f * alpha2 * radius2;
    const float root = sqrt(m * m + product);
    const float inside = m > 0.0f ? product / (root * (root + m)) : 1.0f - m / root;
    const float NdotH2 = NdotH * NdotH;
    return 0.5f * inside / (PI * radius2 * NdotH2 * NdotH2);
}

/// @brief 光る球のつや（つやの式 × 法線と光の向きの内積。光の強さは掛けない）
/// @param center 面から球の中心への向き
/// @param sinAngle 球の見かけの半径の sin
float3 SphereLightSpecular(float3 N, float3 V, float3 center, float sinAngle, float roughness, float3 F0)
{
    const float NdotV = max(dot(N, V), 1.0e-4f);
    const float a = max(roughness, MIN_ROUGHNESS);
    const float alpha2 = a * a * a * a;
    const float3 R = reflect(-V, N);
    sinAngle = clamp(sinAngle, LIGHT_SOURCE_SIN_ALPHA, 0.999f);

    // 反射の向きにいちばん近い、球の中の点
    const float3 toRay = R * max(dot(center, R), 0.0f) - center;
    const float rayDistance = length(toRay);
    const float3 nearest = normalize(center + toRay * min(sinAngle / max(rayDistance, 1.0e-6f), 1.0f));
    const float3 nearestH = normalize(V + nearest);
    const float3 centerH = normalize(V + center);
    const float nearestNdotH = clamp(dot(N, nearestH), 1.0e-3f, 1.0f);
    const float centerNdotH = clamp(dot(N, centerH), 1.0e-3f, 1.0f);

    // 球の見かけの円を、ハーフベクトルの傾きの平面へ写す
    const float radius2 = 0.25f * sinAngle * sinAngle / max(dot(V, centerH), 1.0e-3f);
    const float radius = sqrt(radius2);
    const float nearestTan = sqrt(max(1.0f - nearestNdotH * nearestNdotH, 0.0f)) / nearestNdotH;
    const float centerTan2 = max(1.0f - centerNdotH * centerNdotH, 0.0f) / (centerNdotH * centerNdotH);
    const float diskDistance = rayDistance < sinAngle ? radius * rayDistance / sinAngle : nearestTan + radius;
    // 分布が円より広いほど、円の真ん中のハーフベクトルをそのまま使う
    const float wide = alpha2 / (alpha2 + radius2);
    const float D = AverageGGXOverDisk(
        alpha2, radius2, lerp(diskDistance * diskDistance, centerTan2, wide), lerp(nearestNdotH, centerNdotH, wide));

    const float3 L = normalize(lerp(nearest, center, wide));
    const float NdotL = dot(N, L);
    if (NdotL <= 0.0f)
    {
        return 0.0f.xxx;
    }
    const float3 F = FresnelSchlick(saturate(dot(V, normalize(V + L))), F0);
    return D * GeometrySmith(NdotV, NdotL, a) * F / (4.0f * NdotV);
}

/// @brief 地平線の下に隠れる分を除いた、見かけの大きさ
/// @param sum 余弦で重み付けした向き（z = 面の法線の成分）の長さと、長さで割った z
float ClipQuadShare(AreaLightTables tables, SamplerState linearClamp, float share, float height)
{
    return share * SampleAreaLightTable(tables.amplitudeIndex, linearClamp, float2(height * 0.5f + 0.5f, share)).w;
}

/// @brief 縮めた絵の 1 段を、まわりの 16 画素になめらかな重み（3 次の B スプライン）を付けて引く
float3 SampleSmoothLevel(Texture2D<float4> image, SamplerState linearClamp, float2 uv, uint level)
{
    uint width;
    uint height;
    uint levelCount;
    image.GetDimensions(level, width, height, levelCount);
    const float2 size = float2(width, height);
    const float2 coord = uv * size - 0.5f;
    const float2 f = frac(coord);
    const float2 inverse = 1.0f - f;
    const float2 w0 = inverse * inverse * inverse / 6.0f;
    const float2 w1 = (4.0f - 6.0f * f * f + 3.0f * f * f * f) / 6.0f;
    const float2 w3 = f * f * f / 6.0f;
    const float2 low = w0 + w1;
    const float2 high = 1.0f - low;
    const float2 lowUV = (coord - f - 0.5f + w1 / low) / size;
    const float2 highUV = (coord - f + 1.5f + w3 / high) / size;
    return low.y * (low.x * image.SampleLevel(linearClamp, lowUV, level).rgb
            + high.x * image.SampleLevel(linearClamp, float2(highUV.x, lowUV.y), level).rgb)
        + high.y * (low.x * image.SampleLevel(linearClamp, float2(lowUV.x, highUV.y), level).rgb
            + high.x * image.SampleLevel(linearClamp, highUV, level).rgb);
}

/// @brief 発光面に貼った絵を、光が集まる所を中心にぼかして引く（LocalLight::color に掛ける割合にして返す）
/// @param quad      発光面の角（余弦の分布の真ん中が z の空間）
/// @param direction 届く光を平均した向き
float3 SampleAreaLightTexture(LocalLight light, SamplerState linearClamp, LightQuad quad, float3 direction)
{
    if ((light.flags & kLocalLightHasTexture) == 0u)
    {
        return 1.0f.xxx;
    }
    const float3 right = quad.corner[3] - quad.corner[0];
    const float3 up = quad.corner[1] - quad.corner[0];
    const float3 normal = cross(right, up);
    const float area2 = max(dot(normal, normal), 1.0e-12f);
    const float height = dot(quad.corner[0], normal);
    const float facing = dot(direction, normal);
    const float3 center = direction * (height / (abs(facing) > 1.0e-6f ? facing : 1.0e-6f));
    const float3 hit = center - quad.corner[0];
    const float2 local = float2(dot(cross(hit, up), normal), dot(cross(right, hit), normal)) / area2;

    // 絵の上での広がり（2 x 2 の行列の逆）を求め、同じ面積の円の広さから引く段を決める
    const float spread = max(
        dot(kAreaLightTextureSpread, float2(height * height / area2, dot(center, center))), 1.0e-12f);
    const float3 inverseSpread = float3(dot(right, right), dot(up, up), dot(right, up)) / spread
        + float3(kAreaLightTextureLimit, kAreaLightTextureLimit, 0.0f);
    const float determinant = inverseSpread.x * inverseSpread.y - inverseSpread.z * inverseSpread.z;
    Texture2D<float4> image = ResourceDescriptorHeap[NonUniformResourceIndex(light.emissionIndex)];
    uint width;
    uint rows;
    uint levelCount;
    image.GetDimensions(0u, width, rows, levelCount);
    const float level = clamp(
        0.5f * log2(kAreaLightTextureTexel * float(width) * float(rows) * rsqrt(max(determinant, 1.0e-12f))),
        0.0f, float(levelCount - 1u));
    const uint fine = uint(level);
    const float2 uv = saturate(1.0f - local);
    return lerp(SampleSmoothLevel(image, linearClamp, uv, fine),
        SampleSmoothLevel(image, linearClamp, uv, min(fine + 1u, levelCount - 1u)), level - float(fine)) * light.textureScale;
}

/// @brief 発光面が面を照らす明るさ
struct QuadLighting
{
    float3 diffuse;  // 拡散（面の色と、つやに回った分を掛ける前）
    float3 specular; // つや
};

/// @param light   発光面（光る管は FaceTubeLight で直した物）
/// @param arrived SampleLocalLight の結果
QuadLighting ShadeQuadLight(AreaLightTables tables, SamplerState linearClamp, LocalLight light, LocalLightSample arrived,
    float3 position, float3 N, float3 V, float roughness, float3 F0)
{
    QuadLighting result;
    const float3 radiance = light.color * (arrived.falloff / max(4.0f * light.halfSize.x * light.halfSize.y, 1.0e-6f));
    const LightQuad quad = MakeLightQuad(light, position);
    result.diffuse = radiance * SampleAreaLightTexture(light, linearClamp, quad, arrived.direction)
        * ClipQuadShare(tables, linearClamp, arrived.quadShare, dot(N, arrived.direction));

    // 視線が xz 平面に乗る軸へ直してから、表の行列で変形する
    const float NdotV = saturate(dot(N, V));
    float3 tangent = V - N * dot(N, V);
    const float tangentLength2 = dot(tangent, tangent);
    tangent = tangentLength2 > 1.0e-8f ? tangent * rsqrt(tangentLength2)
        : normalize(abs(N.y) < 0.9f ? cross(N, float3(0.0f, 1.0f, 0.0f)) : cross(N, float3(1.0f, 0.0f, 0.0f)));
    const float3 bitangent = cross(N, tangent);
    const float2 coord = float2(max(roughness, kAreaLightMinRoughness), sqrt(1.0f - NdotV));
    const float4 inverse = SampleAreaLightTable(tables.matrixIndex, linearClamp, coord);
    const float4 amplitude = SampleAreaLightTable(tables.amplitudeIndex, linearClamp, coord);
    LightQuad warped;
    [unroll]
    for (uint i = 0u; i < 4u; ++i)
    {
        const float3 local = float3(dot(quad.corner[i], tangent), dot(quad.corner[i], bitangent), dot(quad.corner[i], N));
        warped.corner[i] = float3(inverse.x * local.x + inverse.y * local.z, local.y, inverse.z * local.x + inverse.w * local.z);
    }
    // 変形で裏返ると和の向きも逆になるので、bitangent の向きに合わせて直す
    const float3 sum = IntegrateQuad(warped) * (dot(cross(tangent, bitangent), N) >= 0.0f ? 1.0f : -1.0f);
    const float share = length(sum);
    result.specular = 0.0f.xxx;
    if (share > 1.0e-9f)
    {
        const float3 direction = sum / share;
        // フレネルは、つやの分布全体で平均した値と、光が集まる向きの値の真ん中にする
        const float3 local = float3(inverse.w * direction.x - inverse.y * direction.z,
            (inverse.x * inverse.w - inverse.y * inverse.z) * direction.y,
            max(inverse.x * direction.z - inverse.z * direction.x, 1.0e-4f));
        const float3 L = normalize(tangent * local.x + bitangent * local.y + N * local.z);
        const float3 fresnel = 0.5f * (F0 * amplitude.x + (1.0f - F0) * amplitude.y
            + amplitude.x * FresnelSchlick(saturate(dot(normalize(L + V), V)), F0));
        result.specular = radiance * SampleAreaLightTexture(light, linearClamp, warped, direction)
            * ClipQuadShare(tables, linearClamp, share, direction.z) * fresnel;
    }
    return result;
}

#endif // AREA_LIGHT_SHADING_HLSLI
