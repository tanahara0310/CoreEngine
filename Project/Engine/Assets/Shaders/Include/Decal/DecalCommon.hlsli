// DecalCommon.hlsli
// デカールの定数・一覧と、箱の中の位置・濃さ・材質の重ね方を求める関数。
// CPU 側 Graphics/Decal/DecalGpuTypes.h とメモリレイアウトを一致させること。
#ifndef DECAL_COMMON_HLSLI
#define DECAL_COMMON_HLSLI

#include "../Common/NormalMap.hlsli"

cbuffer DecalConstants : register(b0)
{
    float3 gRayOrigin;    // 左上の画素を通る視線（奥行き 1m まで）
    uint gDecalCount;     // 貼る枚数
    float3 gRayStepX;     // 右へ 1 画素進んだときの視線の変わり方
    uint gWidth;          // 画面の幅
    float3 gRayStepY;     // 下へ 1 画素進んだときの視線の変わり方
    uint gHeight;         // 画面の高さ
    float2 gProjectionZW; // 深度をカメラからの奥行きへ直す値（proj._33, proj._43）
    uint gDebugTiles;     // 1 なら、升ごとの枚数を色で見せる
    float gPad0_;
};

/// @brief 貼るデカール 1 枚（位置はカメラから見た差で持つ）
struct DecalInstance
{
    float3 boxX;         // 箱の中の x（-0.5〜0.5）= dot(位置, boxX) + boxOffsetX
    float boxOffsetX;
    float3 boxY;
    float boxOffsetY;
    float3 boxZ;
    float boxOffsetZ;
    float3 forward;      // 映す向き（長さ 1）
    float opacity;       // 濃さ（距離で薄くした後）
    float3 color;        // 色の画像に掛ける色（リニア）
    float colorStrength; // 色を混ぜる強さ
    float3 emissive;     // 発光の画像に掛ける色（強さ込み）
    float keepNormal;    // 下の凹凸を残す割合
    uint colorTexture;   // 画像の番号（無ければ kDecalNoTexture）
    uint opacityTexture;
    uint normalTexture;
    uint surfaceTexture;
    uint emissiveTexture;
    uint surfaceMap;     // 質感の画像の並び（kDecalSurfacePacked・kDecalSurfaceRoughness）
    float normalScale;   // 凹凸の画像の傾きの倍率
    float normalStrength; // 凹凸を混ぜる強さ
    float roughness;     // 質感の画像に無いときの粗さ
    float metallic;      // 質感の画像に無いときの金属度
    float roughnessStrength;
    float metallicStrength;
    float2 cellOffset;   // 並べた絵のうち、使う絵の左上（画像の UV）
    float2 cellScale;    // 使う絵の大きさ（画像の UV。1 枚だけなら 1）
    float occlusionStrength;
    float fadeStartCos;  // 面の向きと映す向きの角度で薄くし始める所の cos
    float fadeEndCos;    // 消える所の cos
    float cellMargin;    // 並べた絵の端で止める幅（画像の UV。1 枚だけなら 0）
};

/// @brief 貼る相手の材質
struct DecalSurface
{
    float3 albedo;    // リニア
    float occlusion;
    float3 normal;    // ワールドの法線（長さ 1）
    float roughness;
    float3 emissive;
    float metallic;
};

/// @brief 画素に写っている面の形（位置はカメラから見た差）
struct DecalGeometry
{
    float3 position;
    float3 positionDdx; // 右へ 1 画素進んだときの、面の上の移動量
    float3 positionDdy; // 下へ 1 画素
    float3 faceNormal;  // 凹凸を含まない面の向き
};

/// @brief 升の 1 辺 [画素]（CPU 側 DecalRenderer.cpp と同じ値）
static const uint kDecalTileSize = 16;
/// @brief 升 1 つが持つ印の語の数（1 ビットが 1 枚。32 語 = 1,024 枚）
static const uint kDecalMaskWords = 32;
/// @brief 貼る計算を起動するときの、横 1 列の升の数
static const uint kDecalTilesPerRow = 128;
/// @brief 起動の引数の並びの中の、升の数の場所
static const uint kDecalTileCountIndex = 3;

/// @brief 画像が無いことを表す番号
static const uint kDecalNoTexture = 0xffffffffu;
/// @brief 質感の画像の並び（CPU 側 DecalSurfaceMap と同じ値）
static const uint kDecalSurfacePacked = 0;
static const uint kDecalSurfaceRoughness = 1;
/// @brief 箱の奥行きの端で薄くする幅（箱の奥行きに対する割合）
static const float kDecalDepthFade = 0.1f;
/// @brief 粗さの下限（粗さ 0 は照らさない材質の印）
static const float kDecalMinRoughness = 0.01f;
/// @brief 平らにするとき、面の向きと箱の向きの角度がこの cos の間で、箱の向きから面の向きへ移す（15 度と 5 度）
static const float2 kDecalFlatCos = float2(0.9659f, 0.9962f);

/// @brief 書き換えた画像の印
static const uint kDecalTouchedAlbedoAO = 1u << 0;
static const uint kDecalTouchedNormalRoughness = 1u << 1;
static const uint kDecalTouchedEmissiveMetallic = 1u << 2;

/// @brief 画素を通る視線（奥行き 1m まで）
float3 DecalViewRay(uint2 pixel)
{
    return gRayOrigin + (float)pixel.x * gRayStepX + (float)pixel.y * gRayStepY;
}

/// @brief カメラから見た位置を、箱の中の位置（箱の中は各成分が -0.5〜0.5）にする
float3 DecalBoxPosition(DecalInstance decal, float3 position)
{
    return float3(dot(position, decal.boxX) + decal.boxOffsetX,
        dot(position, decal.boxY) + decal.boxOffsetY,
        dot(position, decal.boxZ) + decal.boxOffsetZ);
}

/// @brief 箱の中の位置や、その変わり方を、絵の上の値にする（足す値は (0.5, 0.5)）
float2 DecalBoxToUV(float2 boxXY)
{
    return float2(boxXY.x, -boxXY.y);
}

/// @brief 箱の奥行きの端と、面の向きで決まる薄まり（0〜1）
/// @param boxZ       箱の中の奥行き（-0.5〜0.5）
/// @param faceNormal 面の向き（凹凸を含まない）
float DecalFade(DecalInstance decal, float boxZ, float3 faceNormal)
{
    const float depthFade = saturate((0.5f - abs(boxZ)) / kDecalDepthFade);
    const float facing = -dot(faceNormal, decal.forward);
    return depthFade * smoothstep(decal.fadeEndCos, decal.fadeStartCos, facing);
}

/// @brief デカールの絵を引くときの値
struct DecalSampling
{
    float2 uv; // 画像の UV
    float2 uvDdx;
    float2 uvDdy;
};

/// @brief 番号の画像を引く
float4 SampleDecalTexture(uint textureIndex, SamplerState decalSampler, DecalSampling sampling)
{
    const Texture2D<float4> decalTexture = ResourceDescriptorHeap[NonUniformResourceIndex(textureIndex)];
    return decalTexture.SampleGrad(decalSampler, sampling.uv, sampling.uvDdx, sampling.uvDdy);
}

/// @brief 絵を引く位置と、にじみの幅を求める
/// @details 並べた絵の 1 つだけを使うときは、隣の絵がにじまない所で止める
DecalSampling MakeDecalSampling(DecalInstance decal, float2 boxXY, DecalGeometry geometry)
{
    DecalSampling sampling;
    sampling.uvDdx = decal.cellScale
        * DecalBoxToUV(float2(dot(geometry.positionDdx, decal.boxX), dot(geometry.positionDdx, decal.boxY)));
    sampling.uvDdy = decal.cellScale
        * DecalBoxToUV(float2(dot(geometry.positionDdy, decal.boxX), dot(geometry.positionDdy, decal.boxY)));
    const float2 halfCell = 0.5f * decal.cellScale;
    const float2 margin = decal.cellMargin > 0.0f
        ? min(max(decal.cellMargin, max(abs(sampling.uvDdx), abs(sampling.uvDdy))), halfCell) : 0.0f;
    const float2 limit = halfCell - margin;
    sampling.uv = decal.cellOffset + halfCell + clamp(DecalBoxToUV(boxXY) * decal.cellScale, -limit, limit);
    return sampling;
}

/// @brief 下の法線に、デカールの凹凸を重ねた法線
/// @param amount 混ぜる割合
float3 BlendDecalNormal(DecalInstance decal, DecalSampling sampling, SamplerState decalSampler,
    float3 surfaceNormal, float3 faceNormal, float amount)
{
    float3 detail = float3(0.0f, 0.0f, 1.0f);
    if (decal.normalTexture != kDecalNoTexture)
    {
        detail = UnpackNormalMap(SampleDecalTexture(decal.normalTexture, decalSampler, sampling));
        detail = normalize(float3(detail.xy * decal.normalScale, max(detail.z, 1.0e-3f)));
    }
    const float3 flatNormal = normalize(lerp(faceNormal, -decal.forward,
        smoothstep(kDecalFlatCos.x, kDecalFlatCos.y, -dot(faceNormal, decal.forward))));
    const float3 base = normalize(lerp(flatNormal, surfaceNormal, decal.keepNormal));
    const float upSign = dot(cross(-decal.forward, decal.boxX), decal.boxY) > 0.0f ? 1.0f : -1.0f;
    const float3 blended = mul(detail, NormalMapTangentFrame(base, decal.boxX, upSign));
    return normalize(lerp(surfaceNormal, blended, amount));
}

/// @brief デカール 1 枚を材質へ重ねる
/// @param touched 書き換えた画像の印
void ApplyDecal(DecalInstance decal, DecalGeometry geometry, SamplerState decalSampler,
    inout DecalSurface surface, inout uint touched)
{
    const float3 box = DecalBoxPosition(decal, geometry.position);
    if (any(abs(box) > 0.5f))
    {
        return;
    }
    float amount = decal.opacity * DecalFade(decal, box.z, geometry.faceNormal);
    if (amount <= 0.0f)
    {
        return;
    }

    const DecalSampling sampling = MakeDecalSampling(decal, box.xy, geometry);

    // 濃さ：濃さの画像があればその赤、無ければ色の画像のアルファ
    float4 color = float4(decal.color, 1.0f);
    if (decal.colorTexture != kDecalNoTexture)
    {
        const float4 texel = SampleDecalTexture(decal.colorTexture, decalSampler, sampling);
        color.rgb *= texel.rgb;
        color.a = texel.a;
    }
    if (decal.opacityTexture != kDecalNoTexture)
    {
        color.a = SampleDecalTexture(decal.opacityTexture, decalSampler, sampling).r;
    }
    amount *= color.a;
    if (amount <= 0.0f)
    {
        return;
    }

    if (decal.colorStrength > 0.0f)
    {
        const float covered = amount * decal.colorStrength;
        surface.albedo = lerp(surface.albedo, color.rgb, covered);
        touched |= kDecalTouchedAlbedoAO;
        // 色を貼った所は、下の面の発光も隠れる
        if (any(surface.emissive > 0.0f))
        {
            surface.emissive *= 1.0f - covered;
            touched |= kDecalTouchedEmissiveMetallic;
        }
    }
    if (decal.normalStrength > 0.0f)
    {
        surface.normal = BlendDecalNormal(decal, sampling, decalSampler,
            surface.normal, geometry.faceNormal, amount * decal.normalStrength);
        touched |= kDecalTouchedNormalRoughness;
    }
    if (max(decal.roughnessStrength, max(decal.metallicStrength, decal.occlusionStrength)) > 0.0f)
    {
        float3 values = float3(1.0f, decal.roughness, decal.metallic); // AO・粗さ・金属度
        if (decal.surfaceTexture != kDecalNoTexture)
        {
            const float3 texel = SampleDecalTexture(decal.surfaceTexture, decalSampler, sampling).rgb;
            values = decal.surfaceMap == kDecalSurfacePacked ? texel : float3(1.0f, texel.r, decal.metallic);
        }
        if (decal.roughnessStrength > 0.0f)
        {
            surface.roughness = max(
                lerp(surface.roughness, values.y, amount * decal.roughnessStrength), kDecalMinRoughness);
            touched |= kDecalTouchedNormalRoughness;
        }
        if (decal.metallicStrength > 0.0f)
        {
            surface.metallic = saturate(lerp(surface.metallic, values.z, amount * decal.metallicStrength));
            touched |= kDecalTouchedEmissiveMetallic;
        }
        if (decal.occlusionStrength > 0.0f)
        {
            surface.occlusion *= lerp(1.0f, values.x, amount * decal.occlusionStrength);
            touched |= kDecalTouchedAlbedoAO;
        }
    }
    if (any(decal.emissive > 0.0f))
    {
        float3 emissive = decal.emissive;
        if (decal.emissiveTexture != kDecalNoTexture)
        {
            emissive *= SampleDecalTexture(decal.emissiveTexture, decalSampler, sampling).rgb;
        }
        surface.emissive += emissive * amount;
        touched |= kDecalTouchedEmissiveMetallic;
    }
}

#endif // DECAL_COMMON_HLSLI
