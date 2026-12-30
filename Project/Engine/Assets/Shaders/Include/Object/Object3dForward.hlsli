// Object3dForward.hlsli
#include "Object3d.hlsli"
#include "ObjectMaterial.hlsli"
#include "../Lighting/LightStructures.hlsli"
#include "../Lighting/LocalLightSample.hlsli"
#include "../Lighting/LightGrid.hlsli"
#include "../Lighting/LightShadowVolume.hlsli"
#include "../Lighting/ShadowLightFloor.hlsli"
#include "../PBR/PBR.hlsli"
#include "FogForward.hlsli"

// ===== カメラ =====
struct Camera
{
    float3 worldPosition;
};

// ===== ConstantBuffer =====
// gMaterial(b0) と マテリアルテクスチャ(t0, t7-t10) は ObjectMaterial.hlsli で定義
ConstantBuffer<Camera> gCamera : register(b2);
ConstantBuffer<LightCounts> gLightCounts : register(b1);
// フォグ。全画面合成パス（HeightFog.CS）と同じ数式・同じ定数を使う（ボリュメトリックの格子は FogForward.hlsli の space6）。
// 不透明フォワードには全画面パスが深度から掛けるので、C++ 側が「何もしない」
// バリアントを差して二重適用を防ぐ（BaseModelRenderer::BindForwardSceneResources）。
// b4 = Water.VS の WaterConstants、b5 = WaterFrameConstants、b6 = AtmosphereApply の
// gAtmosphereAP が使うため、フォワード系で空いている b7 を使う
ConstantBuffer<FogParameters> gFog : register(b7);

// ===== StructuredBuffer (Lights) =====
StructuredBuffer<DirectionalLightData> gDirectionalLights : register(t1);
StructuredBuffer<LocalLight> gLocalLights : register(t2);  // 点光源・スポット・エリアの表
StructuredBuffer<uint> gLightGridList : register(t3);      // 画面用の格子に入っているライトの、表の行の番号
StructuredBuffer<uint> gLightGridCells : register(t4);     // 画面用の格子の升ごとの、届くライトの印
StructuredBuffer<uint> gLightProfiles : register(t5);      // 配光の表
Texture3D<float4> gLightShadowVolume : register(t0, space8); // 点光源・スポット・エリアの影の格子
SamplerState gLightShadowVolumeSampler : register(s0, space8);

// ===== RT Shadow Mask =====
// DXRレイトレ影のスクリーン空間マスク（メインライト分・GameView解像度）。
// 旧従来型シャドウマップ gShadowMap(t6) の置き換え（2026-07-25）。
// C++側は DeferredLightingPass::Setup が毎フレーム供給し、
// マスク未提供フレームは white1x1（=影なし）がバインドされる。
Texture2D<float> gRTShadowMask : register(t6);

// ===== ライティング計算ヘルパー =====

/// @brief メインライトの RT シャドウマスクを画面の位置で読む（全ディレクショナルライト共通）
/// @details 1x1 のダミー（マスク未提供・非 DXR 環境）は「影なし」の 1 を返す。座標はマスクの範囲へクランプして読む
float LoadForwardRTShadow(float2 screenPosition)
{
    float rtW, rtH;
    gRTShadowMask.GetDimensions(rtW, rtH);
    if (rtW > 1.0f && rtH > 1.0f)
    {
        int2 coord = int2(clamp(screenPosition, float2(0.0f, 0.0f), float2(rtW - 1.0f, rtH - 1.0f)));
        return gRTShadowMask.Load(int3(coord, 0)).r;
    }
    return 1.0f;
}

/// @brief 空の環境光が無いときの代わりの環境光（ディレクショナルライトの半球ランバート）
/// @details DeferredLighting の代わりの環境光と同じく、影の中にも kShadowLightFloor だけ残す
float3 CalculateFallbackAmbient(VertexShaderOutput input, float3 albedo, float metallic, float ao)
{
    float ambientShadow = ApplyShadowLightFloor(LoadForwardRTShadow(input.position.xy));
    float3 ambient = float3(0.0f, 0.0f, 0.0f);
    for (uint i = 0; i < gLightCounts.directionalLightCount; ++i)
    {
        if (gDirectionalLights[i].enabled == 0)
            continue;
        float3 L = normalize(-gDirectionalLights[i].direction);
        ambient += CalculateHalfLambertAmbient(input.normal, L,
            gDirectionalLights[i].color.rgb, gDirectionalLights[i].intensity, albedo, metallic, ao) * ambientShadow;
    }
    return ambient;
}

/// @brief ディレクショナルライトのライティングを計算
/// @details 影の中の直接光は 0（拡散もスペキュラも）。影の中の明るさは環境光が受け持つ
void CalculateDirectionalLights(
    VertexShaderOutput input,
    float3 albedo, float metallic, float roughness, float ao, float3 toEye,
    inout float3 totalDiffuse, inout float3 totalSpecular)
{
    float rtShadow = LoadForwardRTShadow(input.position.xy);

    for (uint i = 0; i < gLightCounts.directionalLightCount; ++i)
    {
        if (gDirectionalLights[i].enabled == 0)
            continue;

        LightingResult result = CalculateDirectionalLightPBR(
            input.normal, gDirectionalLights[i].direction,
            gDirectionalLights[i].color.rgb, gDirectionalLights[i].intensity,
            toEye, albedo, metallic, roughness, ao);
        totalDiffuse += result.diffuse * rtShadow;
        totalSpecular += result.specular * rtShadow;
    }
}

/// @brief 点光源・スポット・エリアのライティングを計算（画面用の格子の升に届くライトだけ。影は影の格子から読む）
void CalculateLocalLights(
    VertexShaderOutput input,
    float3 albedo, float metallic, float roughness, float ao, float3 toEye,
    inout float3 totalDiffuse)
{
    const float3 N = normalize(input.normal);
    const float3 V = normalize(toEye);
    float3 lit = float3(0.0f, 0.0f, 0.0f);
    LightGridCursor cursor = BeginScreenLightGrid(gLightGridCells, gLightCounts, input.worldPosition);
    uint listIndex;
    [loop]
    while (NextGridLight(gLightGridCells, cursor, listIndex))
    {
        const LocalLight light = gLocalLights[gLightGridList[listIndex]];
        LocalLightSample arrived;
        if (SampleLocalLight(light, gLightProfiles, input.worldPosition, kLocalLightMinDistance, arrived))
        {
            lit += CalculatePBRLighting(
                N, V, arrived.direction, light.color, arrived.attenuation, albedo, metallic, roughness, ao);
        }
    }
    totalDiffuse += lit * ReadLightShadowRatio(
        gLightShadowVolume, gLightShadowVolumeSampler, gLightCounts, input.worldPosition, N);
}

/// @brief 全ライトの PBR ライティングを計算
float3 CalculateAllLighting(
    VertexShaderOutput input,
    float3 albedo,
    float metallic,
    float roughness,
    float ao,
    float3 toEye,
    float4 textureColor)
{
    float3 totalDiffuse = float3(0.0f, 0.0f, 0.0f);
    float3 totalSpecular = float3(0.0f, 0.0f, 0.0f);

    CalculateDirectionalLights(input, albedo, metallic, roughness, ao, toEye, totalDiffuse, totalSpecular);
    CalculateLocalLights(input, albedo, metallic, roughness, ao, toEye, totalDiffuse);

    return totalDiffuse + totalSpecular;
}

// ===== ピクセルシェーダー出力 =====
struct PixelShaderOutput
{
    float4 color : SV_TARGET0;
};
