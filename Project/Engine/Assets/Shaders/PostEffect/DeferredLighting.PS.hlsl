#include "FullScreen.hlsli"
#include "../Include/Lighting/LightStructures.hlsli"
#include "../Include/PBR/PBR.hlsli"
#include "../Include/Common/DepthReconstruction.hlsli"
#include "../Include/Common/ColorSpace.hlsli" // Luminance / ACESFilm
// 水中ライティング置換の関数群（PI / Luminance に依存するため PBR / ColorSpace の後）
#include "../Include/Lighting/ShadowLightFloor.hlsli"
#include "../Include/Lighting/UnderwaterLighting.hlsli"
#include "../Include/Lighting/WetSurface.hlsli"
#include "../Include/Lighting/Translucency.hlsli"
#include "../Include/Lighting/DDGICommon.hlsli"
#include "../Cloud/Common/CloudShadowCommon.hlsli"
// RT コースティクスの結果の 1 画素が受け持つ画面の画素と、画面の画素への引き伸ばしの重み
#include "../Water/Common/WaterRTResolution.hlsli"

// ============================================================
// G-Buffer テクスチャ
// ============================================================
Texture2D<float4> gAlbedoAO : register(t0);
Texture2D<float4> gNormalRoughness : register(t1);
Texture2D<float4> gEmissiveMetallic : register(t2);
Texture2D<float> gSceneDepth : register(t3); // WorldPosition ターゲット廃止に伴い深度から復元する

// ============================================================
// ライトデータ
// ============================================================
ConstantBuffer<LightCounts> gLightCounts : register(b1);
StructuredBuffer<DirectionalLightData> gDirectionalLights : register(t4);
StructuredBuffer<PointLightData> gPointLights : register(t5);
StructuredBuffer<SpotLightData> gSpotLights : register(t6);
StructuredBuffer<AreaLightData> gAreaLights : register(t7);

// ============================================================
// カメラ
// ============================================================
struct Camera
{
    float3 worldPosition;
};
ConstantBuffer<Camera> gCamera : register(b2);

// ============================================================
// ビューごとの定数（深度復元行列・背景色）
// ============================================================
// gCamera（b2）は BaseModelRenderer の WVP 用 CBV を共有しており、フレーム更新時に 1 回しか書かれない。
// ビューごとに変わる値は、毎ビュー更新される専用 CBV として別に持つ。
struct DeferredViewParams
{
    float4x4 invViewProj;
    float4 backgroundColor; // 物が映っていない画素の色（リニア）
};
ConstantBuffer<DeferredViewParams> gDeferredView : register(b7);

// ============================================================
// RT シャドウマスク（ライトごとに独立したテクスチャ）
// ============================================================
Texture2D<float> gRTShadowMask0 : register(t12);
Texture2D<float> gRTShadowMask1 : register(t13);
Texture2D<float> gRTShadowMask2 : register(t14);
Texture2D<float> gRTShadowMask3 : register(t15);

// 点光源・スポット・エリアの RT シャドウマスク（影を落とす 4 灯まで。撃っていない枠は 1x1 の白）
Texture2D<float> gRTLocalShadowMask0 : register(t22);
Texture2D<float> gRTLocalShadowMask1 : register(t23);
Texture2D<float> gRTLocalShadowMask2 : register(t24);
Texture2D<float> gRTLocalShadowMask3 : register(t25);

// 局所ライトの影の枠に割り当てたライト（C++ 側 DeferredLightingTechnique::RTLocalShadowSlots と一致させること）
// 値は「ライトの種類 << 16 | 種類ごとのライトの番号」。0xFFFFFFFF の枠は使わない
struct RTLocalShadowSlots
{
    uint key0;
    uint key1;
    uint key2;
    uint key3;
};
ConstantBuffer<RTLocalShadowSlots> gRTLocalShadow : register(b10);

static const uint kRTLocalShadowPoint = 1u;
static const uint kRTLocalShadowSpot = 2u;
static const uint kRTLocalShadowArea = 3u;

/// @brief 局所ライトの影（影の枠が無いライトは 1 = 影なし）
float LoadRTLocalShadow(uint lightType, uint lightIndex, int3 loadCoord)
{
    const uint key = (lightType << 16) | lightIndex;
    if (gRTLocalShadow.key0 == key) return gRTLocalShadowMask0.Load(loadCoord).r;
    if (gRTLocalShadow.key1 == key) return gRTLocalShadowMask1.Load(loadCoord).r;
    if (gRTLocalShadow.key2 == key) return gRTLocalShadowMask2.Load(loadCoord).r;
    if (gRTLocalShadow.key3 == key) return gRTLocalShadowMask3.Load(loadCoord).r;
    return 1.0f;
}

// ============================================================
// SSAO テクスチャ（スクリーンスペース AO）
// ============================================================
Texture2D<float4> gSSAO : register(t16);

// ============================================================
// Water Caustics テクスチャ
// ============================================================
Texture2D<float4> gWaterCaustics : register(t17);

// コースティクスのデバッグ表示＋水中ライティング設定
// （C++ 側 DeferredLightingTechnique::WaterCausticsDebugSettings と一致させること）
struct WaterCausticsDebug
{
    uint debugViewMode;
    float debugDisplayScale;
    // ===== 水中ライティング（直接光の二重計上排除） =====
    // 1 = 水中ピクセルのメインライト直接光をコースティクス（完全な透過直接光）で置換し、
    //     アンビエントを Beer–Lambert で減衰させる。RT コースティクス合成フレームのみ 1。
    uint waterVolumeEnabled;
    float waterHeight;         // 水面の基準高さ（波なしの平面近似）
    float2 regionCenterXZ;     // 水面メッシュのワールドXZ範囲（RTWaterCaustics と同じ矩形）
    float2 regionHalfExtentXZ;
    float3 absorptionCoeff;    // 波長依存の吸収係数 σa [1/m]（水面描画と同値）
    float padding0;
};
ConstantBuffer<WaterCausticsDebug> gWaterCausticsDebug : register(b5);

// ============================================================
// 空アンビエント（大気散乱 Sky-View LUT の SH9 射影。Sky Light 相当）
// ============================================================
// gSkyIrradianceSH には放射照度畳み込み済みの SH9 係数が入っており、
// Σ c_i・Y_i(N) がそのまま「法線 N に対する空からの放射照度 / π」になる。
StructuredBuffer<float4> gSkyIrradianceSH : register(t18);
ConstantBuffer<SkyAmbientParams> gSkyAmbient : register(b6);

// プリフィルタ済み空スペキュラキューブマップ（空＋雲。Sky Light のスペキュラ相当）
// AtmosphereManager が Sky-View LUT＋雲レイマーチから毎フレーム生成する。
// kSkySpecularMipCount ミップ。輝度は空（SkyAtmosphere.PS）と同一ドメイン。
TextureCube<float4> gSkySpecularMap : register(t19);

// ============================================================
// 動く光の照り返し（DDGI）
// ============================================================
// DDGIScreenIrradiance.CS.hlsl が画面と同じか縦横半分の解像度で書いた照り返し（rgb = 強さを掛ける前 / a = 使った割合）。
// 入れ物の中では空の光の拡散をこの値に置き換える。enabled が 0 のフレームは読まない
Texture2D<float4> gDDGIScreen : register(t27);

// C++ 側 DeferredLightingTechnique::DDGILightingParams と一致させること
struct DDGILightingParams
{
    uint enabled;    // 1 = gDDGIScreen を読む
    uint debugView;  // 1 = 白い面が環境光の拡散で受ける明るさだけを出す / 2 = 読んでいる段を色で出す（gDDGIScreen の rgb が段ごとの割合）
    float intensity; // 照り返しの強さ
    uint padding0;
};
ConstantBuffer<DDGILightingParams> gDDGILighting : register(b12);

// ============================================================
// 物の映り込み（レイトレーシング反射）
// ============================================================
// RTReflection.CS.hlsl が画面の解像度で書く（rgb = 面に入ってくる光の明るさ / a = 空の映り込みを置き換える割合）。
// レイを撃っていないフレームは 1x1 の白なので、寸法で見分ける
Texture2D<float4> gRTReflection : register(t28);

// ============================================================
// 雲シャドウ（雲が地面へ落とす影）
// ============================================================
// CloudShadowMapPass が Deferred ライティングより前に生成する太陽方向の雲透過率。
// 雲が無効なフレームは差されないので、寸法 1x1 のダミーで無効化を検出する。
Texture2D<float> gCloudShadowMap : register(t20);
ConstantBuffer<CloudShadowConstants> gCloudShadow : register(b8);

// ============================================================
// 濡れ跡（水が引いたあとの濡れた面。WetSurface.hlsli）
// ============================================================
// G-Buffer のモーションベクターの a = 1 は動く物（スキンメッシュ）。動く物には濡れ跡を付けない
Texture2D<float4> gGBufferMotion : register(t21);

// C++ 側 DeferredLightingTechnique::WetSurfaceConstants と一致させること
struct WetSurfaceConstants
{
    uint enabled;              // 1 = 濡れ跡を描く
    float bottomHeight;        // 表の下端（今の水面の高さ）[m]
    float samplesPerMeter;     // 1 m あたりの標本の数
    uint swashEnabled;         // 1 = 浜を上がった膜の濡れ跡（gSwashWetness）を読む
    float2 regionCenterXZ;     // 水面の範囲
    float2 regionHalfExtentXZ;
    float2 swashOriginXZ;      // 浜を上がった膜の濡れ跡のテクセル (0, 0) のワールド XZ [m]
    float swashTexelsPerMeter; // 浜を上がった膜の濡れ跡の 1 m あたりのテクセル数
    float swashRestHeight;     // 今の静水面の高さ [m]
    float4 wetness[kWetSurfaceTableVectorCount]; // 下端から上へ並べた濡れ具合（4 つずつ詰める）
};
ConstantBuffer<WetSurfaceConstants> gWetSurface : register(b9);

float LoadWetSurfaceSample(uint n)
{
    return gWetSurface.wetness[n >> 2][n & 3u];
}

// 浜を上がった膜の濡れ跡（岸の格子の頂点ごとの値。WaterShoreMeshDisplacement.CS）。
// x = 砂の暗さ・y = 砂のつや [0,1]、z = 今の静水面からの砂の高さ [m]
Texture2D<float4> gSwashWetness : register(t26);

/// @brief 砂の高さからこの高さまで上の面は、浜を上がった膜の濡れ跡をそのまま付け、その倍の高さで 0 にする [m]
static const float kSwashWetSurfaceMargin = 0.25f;

SamplerState gSampler : register(s0);

/// @brief 浜を上がった膜の濡れ跡（x = 暗さ・y = つや [0,1]）
/// @details 岸の格子の頂点の値を位置で補間する。砂の高さより上の面ほど弱める。水面の範囲と格子の外は 0
float2 SampleSwashWetness(float3 worldPos)
{
    if (any(abs(worldPos.xz - gWetSurface.regionCenterXZ) > gWetSurface.regionHalfExtentXZ))
    {
        return float2(0.0f, 0.0f);
    }
    uint width;
    uint height;
    gSwashWetness.GetDimensions(width, height);
    const float2 texel = (worldPos.xz - gWetSurface.swashOriginXZ) * gWetSurface.swashTexelsPerMeter;
    if (any(texel < 0.0f) || any(texel > float2(width - 1u, height - 1u)))
    {
        return float2(0.0f, 0.0f);
    }
    const float4 wet = gSwashWetness.SampleLevel(gSampler, (texel + 0.5f) / float2(width, height), 0.0f);
    const float aboveSand = worldPos.y - (gWetSurface.swashRestHeight + wet.z);
    return saturate(wet.xy) * (1.0f - smoothstep(kSwashWetSurfaceMargin, 2.0f * kSwashWetSurfaceMargin, aboveSand));
}

/// @brief 画面より粗い結果の引き伸ばしで、面からの距離の比に掛ける鋭さ（比 1/鋭さ で重みが 1/e）
static const float kTraceUpsamplePlaneSharpness = 100.0f;

/// @brief 画面より粗い結果の引き伸ばしで、合わない画素に残す重みの下限（合う画素が無いときは双線形の重みだけで混ぜる）
static const float kTraceUpsampleMinGeometryWeight = 1.0e-3f;

/// @brief 画面と同じか半分の解像度で書いた結果を、画面の画素で読む
/// @param image      結果の画像（画面の画素数か、縦横半分）
/// @param pixelCoord 画面の画素
/// @param worldPos   画素に写っている点
/// @param normal     画素に写っている面の法線
/// @details 画面より粗い結果は、画素に写っている面と同じ面（面からの距離と法線が近い）の画素だけを双線形の重みで混ぜる
float4 SampleTraceResolutionImage(Texture2D<float4> image, uint2 pixelCoord, float3 worldPos, float3 normal)
{
    uint traceWidth = 1;
    uint traceHeight = 1;
    image.GetDimensions(traceWidth, traceHeight);
    uint fullWidth = 1;
    uint fullHeight = 1;
    gSceneDepth.GetDimensions(fullWidth, fullHeight);
    const uint traceScale = GetWaterRTTraceScale(fullWidth, traceWidth);
    if (traceScale == 1)
    {
        return image.Load(int3(pixelCoord, 0));
    }

    const uint2 fullSize = uint2(fullWidth, fullHeight);
    const WaterRTUpsampleTaps taps = BuildWaterRTUpsampleTaps(pixelCoord, traceScale, uint2(traceWidth, traceHeight));
    const float viewDistance = max(length(worldPos - gCamera.worldPosition), 1.0e-3f);
    float4 valueSum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float weightSum = 0.0f;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const uint2 sourcePixel = WaterRTTraceToFullPixel(uint2(taps.coord[i]), traceScale, fullSize);
        const float sourceNdcDepth = gSceneDepth.Load(int3(sourcePixel, 0));
        float geometryWeight = kTraceUpsampleMinGeometryWeight;
        if (!IsBackgroundDepth(sourceNdcDepth))
        {
            const float2 sourceUV = (float2(sourcePixel) + 0.5f) / float2(fullSize);
            const float3 sourceWorldPos =
                ReconstructWorldPosition(ScreenUVToNDC(sourceUV), sourceNdcDepth, gDeferredView.invViewProj);
            const float3 sourceNormal = normalize(gNormalRoughness.Load(int3(sourcePixel, 0)).rgb * 2.0f - 1.0f);
            const float planeDistance = abs(dot(sourceWorldPos - worldPos, normal)) / viewDistance;
            const float normalWeight = pow(saturate(dot(normal, sourceNormal)), 8.0f);
            geometryWeight = max(
                exp(-planeDistance * kTraceUpsamplePlaneSharpness) * normalWeight, kTraceUpsampleMinGeometryWeight);
        }
        const float weight = taps.weight[i] * geometryWeight;
        valueSum += image.Load(int3(taps.coord[i], 0)) * weight;
        weightSum += weight;
    }
    return (weightSum > 0.0f) ? valueSum / weightSum : image.Load(int3(taps.coord[0], 0));
}

/// @brief 画素の水のコースティクス（rgb = 水面を通って届く日光・a = 水に覆われている割合）
float4 SampleWaterCaustics(uint2 pixelCoord, float3 worldPos, float3 normal)
{
    return SampleTraceResolutionImage(gWaterCaustics, pixelCoord, worldPos, normal);
}

// ============================================================
// 入出力
// ============================================================
struct PixelShaderInput
{
    float4 position : SV_POSITION;
    float2 texcoord : TEXCOORD0;
};
struct PixelShaderOutput
{
    float4 color : SV_Target;
};

// ============================================================
// メインシェーダー
// ============================================================
PixelShaderOutput main(PixelShaderInput input)
{
    PixelShaderOutput output;

    // G-Buffer は Load() でポイントサンプリング（バイリニア補間によるフラグ/法線の破損を防止）
    int3 loadCoord = int3(input.position.xy, 0);
    float4 albedoAO = gAlbedoAO.Load(loadCoord);
    float4 normalRoughness = gNormalRoughness.Load(loadCoord);
    float4 emissiveMetallic = gEmissiveMetallic.Load(loadCoord);
    float ndcDepth = gSceneDepth.Load(loadCoord);

    // ===== 背景ピクセル検出 =====
    // 深度クリア値（1.0）のピクセルは未描画の背景。カメラの背景色で塗る
    if (IsBackgroundDepth(ndcDepth))
    {
        output.color = float4(gDeferredView.backgroundColor.rgb, 1.0f);
        return output;
    }

    // ===== ワールド座標復元 =====
    float depthW, depthH;
    gSceneDepth.GetDimensions(depthW, depthH);
    float2 screenUV = input.position.xy / float2(depthW, depthH);
    float3 worldPos = ReconstructWorldPosition(ScreenUVToNDC(screenUV), ndcDepth, gDeferredView.invViewProj);

    // モード 1/2 は「コースティクス入力そのもの」の表示なのでここで即返す。
    // 3 以降は水中ライティング置換が絡むため、GBuffer 展開後（関数末尾）で処理する。
    if (gWaterCausticsDebug.debugViewMode == 1 || gWaterCausticsDebug.debugViewMode == 2)
    {
        float3 rawCaustics = 0.0f.xxx;
        float causticsW, causticsH;
        gWaterCaustics.GetDimensions(causticsW, causticsH);
        if (causticsW > 1.0f && causticsH > 1.0f)
        {
            const float3 debugNormal = normalize(normalRoughness.rgb * 2.0f - 1.0f);
            rawCaustics = SampleWaterCaustics(uint2(loadCoord.xy), worldPos, debugNormal).rgb
                * gWaterCausticsDebug.debugDisplayScale;
        }

        if (gWaterCausticsDebug.debugViewMode == 1)
        {
            output.color = float4(rawCaustics, 1.0f);
            return output;
        }

        float luminance = Luminance(rawCaustics);
        output.color = float4(luminance.xxx, 1.0f);
        return output;
    }

    // ===== アンリットマテリアル検出 =====
    // GBuffer.PS.hlsl は enableLighting==0 のとき normalRoughness.a=0.0 のセンチネル値を書き込み、
    // emissiveMetallic.rgb にアンリットカラーを格納する（ライト時の roughness は 0.01 以上に丸められる）。
    if (normalRoughness.a == 0.0f)
    {
        output.color = float4(emissiveMetallic.rgb, 1.0f);
        return output;
    }

    // 共通パラメータ展開
    float3 albedo = albedoAO.rgb;
    float3 N = normalize(normalRoughness.rgb * 2.0f - 1.0f);
    float3 V = normalize(gCamera.worldPosition - worldPos);

    // ===== RT シャドウマスク配列（ライトごとに独立） =====
    // 幅1以下のテクスチャは未使用（未ディスパッチ）。その場合は影なしで描画する
    // （従来型シャドウマップのPCFフォールバックは2026-07-25に全廃・DXR前提）。
    float rtW0, rtH0;
    gRTShadowMask0.GetDimensions(rtW0, rtH0);
    bool useRTShadow = (rtW0 > 1.0f && rtH0 > 1.0f);

    // ===== 雲シャドウ =====
    // 雲が無効なフレームは差されないので、同じく寸法で有効・無効を判定する
    float csW, csH;
    gCloudShadowMap.GetDimensions(csW, csH);
    bool useCloudShadow = (csW > 1.0f && csH > 1.0f && gCloudShadow.sceneStrength > 0.0f);

    // ============================================================
    // PBR ライティングパス（常にここに到達）
    // ============================================================
    const float materialAO = saturate(albedoAO.a);
    float ao = materialAO;

    // SSAO テクスチャが有効な場合（幅 > 1）は AO 値に乗算する
    {
        float ssaoW, ssaoH;
        gSSAO.GetDimensions(ssaoW, ssaoH);
        if (ssaoW > 1.0f && ssaoH > 1.0f)
        {
            float ssaoVal = gSSAO.Load(loadCoord).r;
            ao *= ssaoVal;
        }
    }

    float roughness = saturate(normalRoughness.a);
    float metallic;
    float translucency;
    DecodeMetallicTranslucency(emissiveMetallic.a, metallic, translucency);
    float3 emissive = emissiveMetallic.rgb;
    float3 F0 = lerp(float3(DIELECTRIC_F0, DIELECTRIC_F0, DIELECTRIC_F0), albedo, metallic);

    // ===== 水中判定（直接光の二重計上排除） =====
    // 水中の床が受け取る太陽光は「水面で屈折・吸収・集光された透過光」であり、
    // それは RT コースティクスが全量を計算している。ここで通常の直接光も加算すると
    // 同じ光を二重に計上することになるため、水中ピクセルではメインライトの直接光を
    // コースティクスへクロスフェードで置換する。
    // 判定・濡れ暗色化・合成の詳細は Include/Lighting/UnderwaterLighting.hlsli を参照。
    // gWaterCaustics のサンプルはここで 1 回だけ行い、以降（合成・デバッグ）で再利用する。
    float4 waterCausticsSample = 0.0f.xxxx;
    bool hasWaterCaustics = false;
    {
        float causticsW, causticsH;
        gWaterCaustics.GetDimensions(causticsW, causticsH);
        if (causticsW > 1.0f && causticsH > 1.0f)
        {
            hasWaterCaustics = true;
            waterCausticsSample = SampleWaterCaustics(uint2(loadCoord.xy), worldPos, N);
        }
    }

    const UnderwaterContext underwater = BuildUnderwaterContext(
        waterCausticsSample,
        gWaterCausticsDebug.waterVolumeEnabled,
        gWaterCausticsDebug.waterHeight,
        gWaterCausticsDebug.absorptionCoeff,
        worldPos);
    const float underwaterFactor = underwater.factor;
    const float3 underwaterAmbientT = underwater.ambientTransmittance;

    // 濡れ跡（水が引いたあとの濡れた面）。動く物には付けない。
    // 潮の濡れ跡は暗さとつやに同じ値、浜を上がった膜の濡れ跡は暗さとつやに別の値を使い、大きい方を取る
    float wetness = 0.0f;
    float glossWetness = 0.0f;
    if (gWetSurface.enabled != 0 && gGBufferMotion.Load(loadCoord).a < 0.5f)
    {
        wetness = SampleWetSurface(
            worldPos, gWetSurface.bottomHeight, gWetSurface.samplesPerMeter,
            gWetSurface.regionCenterXZ, gWetSurface.regionHalfExtentXZ);
        glossWetness = wetness;
        if (gWetSurface.swashEnabled != 0)
        {
            const float2 swashWetness = SampleSwashWetness(worldPos);
            wetness = max(wetness, swashWetness.x);
            glossWetness = max(glossWetness, swashWetness.y);
        }
    }
    // 水中の面の粗さは変えない（水中の照らし方に任せる）
    roughness = ApplyWetRoughness(roughness, glossWetness * (1.0f - underwaterFactor));

    // 濡れ暗色化（★F0 計算の後・albedo を使うすべてのライティングの前★）
    albedo = ApplyWetDarkening(albedo, max(underwaterFactor, wetness));

    float3 Lo = float3(0.0f, 0.0f, 0.0f);

    // 水中置換で「消したメインライト直接光」の量（デバッグ用の連続性チェックに使う）。
    // 波打ち際で waterCaustics とこの値が一致していれば水面線で明るさが跳ねない。
    float3 replacedMainLight = float3(0.0f, 0.0f, 0.0f);

    // ============================================================
    // PBR ライティング
    // ============================================================

    // ディレクショナルライト
    for (uint di = 0; di < gLightCounts.directionalLightCount; ++di)
    {
        DirectionalLightData dL = gDirectionalLights[di];
        if (!dL.enabled)
            continue;
        float3 L = normalize(-dL.direction);

        // ライトインデックスに対応する RT シャドウマスクを選択（未使用時は影なし）。
        // 影の中の直接光は 0（拡散もスペキュラも）。影の中の明るさは空の環境光が受け持つ
        float shadowFactor = 1.0f;
        if (useRTShadow)
        {
            if      (di == 0) shadowFactor = gRTShadowMask0.Load(loadCoord).r;
            else if (di == 1) shadowFactor = gRTShadowMask1.Load(loadCoord).r;
            else if (di == 2) shadowFactor = gRTShadowMask2.Load(loadCoord).r;
            else              shadowFactor = gRTShadowMask3.Load(loadCoord).r;
        }

        // 雲影。RT シャドウとは別に底上げする（雲影は柔らかく、影の中でも空からの
        // 光が回り込むので、ジオメトリの影ほど暗く落とさない）
        if (useCloudShadow)
        {
            float cloudShadow = SampleCloudShadow(gCloudShadowMap, gSampler, worldPos, L, gCloudShadow);
            shadowFactor *= lerp(1.0f, cloudShadow, gCloudShadow.sceneStrength);
        }

        float3 dirContribution =
            CalculatePBRLighting(N, V, L, dL.color.rgb, dL.intensity, albedo, metallic, roughness, ao)
            * shadowFactor;
        if (translucency > 0.0f)
        {
            dirContribution += CalculateThinTranslucency(N, V, L, dL.color.rgb, dL.intensity, albedo, translucency)
                * shadowFactor;
        }

        if (di == 0)
        {
            // メインライト（コースティクスの光源）: 水中では透過直接光の全量を
            // コースティクスが持つため、通常の直接光はクロスフェードで消す。
            replacedMainLight = dirContribution * underwaterFactor;
            dirContribution *= (1.0f - underwaterFactor);
        }
        else
        {
            // コースティクス非対象の補助ディレクショナルライトは透過率減衰のみ（近似）
            dirContribution *= underwaterAmbientT;
        }

        Lo += dirContribution;
    }

    // ポイントライト（PBR: 逆二乗則 + 距離レンジ減衰）
    for (uint pi = 0; pi < gLightCounts.pointLightCount; ++pi)
    {
        PointLightData pL = gPointLights[pi];
        if (!pL.enabled)
            continue;
        float3 tv = pL.position - worldPos;
        float d = length(tv);
        if (d >= pL.radius)
            continue;
        float3 L = normalize(tv);
        // 物理ベース: 純粋な逆二乗則（intensity は光度 [cd] 由来。最小距離 10cm でクランプ）
        float attenuation = 1.0f / max(d * d, 0.01f);
        float distRatio = d / pL.radius;
        float rangeFactor = saturate(1.0f - distRatio * distRatio * distRatio * distRatio);
        attenuation *= rangeFactor * rangeFactor;
        float3 pointContribution =
            CalculatePBRLighting(N, V, L, pL.color.rgb, pL.intensity * attenuation, albedo, metallic, roughness, ao);
        if (translucency > 0.0f)
        {
            pointContribution += CalculateThinTranslucency(N, V, L, pL.color.rgb, pL.intensity * attenuation, albedo, translucency);
        }
        Lo += pointContribution * LoadRTLocalShadow(kRTLocalShadowPoint, pi, loadCoord);
    }

    // スポットライト（PBR: 逆二乗則 + コーン減衰）
    for (uint si = 0; si < gLightCounts.spotLightCount; ++si)
    {
        SpotLightData sL = gSpotLights[si];
        if (!sL.enabled)
            continue;
        float3 tv = sL.position - worldPos;
        float d = length(tv);
        if (d >= sL.distance)
            continue;
        float3 L = normalize(tv);
        // 物理ベース: 純粋な逆二乗則（ポイントライトと同一式）
        float attenuation = 1.0f / max(d * d, 0.01f);
        float sDistRatio = d / sL.distance;
        float sRangeFactor = saturate(1.0f - sDistRatio * sDistRatio * sDistRatio * sDistRatio);
        attenuation *= sRangeFactor * sRangeFactor;
        float cosTheta = dot(-L, normalize(sL.direction));
        if (cosTheta < sL.cosAngle)
            continue;
        float spotFactor = saturate((cosTheta - sL.cosAngle) / (sL.cosFalloffStart - sL.cosAngle));
        attenuation *= spotFactor;
        float3 spotContribution =
            CalculatePBRLighting(N, V, L, sL.color.rgb, sL.intensity * attenuation, albedo, metallic, roughness, ao);
        if (translucency > 0.0f)
        {
            spotContribution += CalculateThinTranslucency(N, V, L, sL.color.rgb, sL.intensity * attenuation, albedo, translucency);
        }
        Lo += spotContribution * LoadRTLocalShadow(kRTLocalShadowSpot, si, loadCoord);
    }

    // エリアライト（PBR: 最近接点計算 + PBR ライティング）
    for (uint ai = 0; ai < gLightCounts.areaLightCount; ++ai)
    {
        AreaLightData aL = gAreaLights[ai];
        if (!aL.enabled)
            continue;

        // 最近接点計算（Forward の Lighting.hlsli CalculateAreaLight と同等）
        float3 toLight = aL.position - worldPos;
        float distToPlane = dot(toLight, aL.normal);
        float3 projectedPoint = worldPos + aL.normal * distToPlane;
        float3 offset = projectedPoint - aL.position;
        float u = dot(offset, aL.right);
        float v = dot(offset, aL.up);
        float halfW = aL.width * 0.5f;
        float halfH = aL.height * 0.5f;
        float clampedU = clamp(u, -halfW, halfW);
        float clampedV = clamp(v, -halfH, halfH);
        float3 closestPoint = aL.position + aL.right * clampedU + aL.up * clampedV;

        float3 toClosest = closestPoint - worldPos;
        float dist = length(toClosest);
        if (dist >= aL.range)
            continue;
        float3 L = toClosest / max(dist, 0.001f);

        // 物理ベース: 純粋な逆二乗則 + 範囲窓関数（intensity は 輝度[nt]×面積 由来）
        float aDistRatio = dist / aL.range;
        float aRangeFactor = saturate(1.0f - aDistRatio * aDistRatio * aDistRatio * aDistRatio);
        float distAttenuation = aRangeFactor * aRangeFactor / max(dist * dist, 0.01f);

        float shapeFactor = 1.0f;
        float outsideU = max(0.0f, abs(u) - halfW);
        float outsideV = max(0.0f, abs(v) - halfH);
        float outsideDist = sqrt(outsideU * outsideU + outsideV * outsideV);
        if (outsideDist > 0.001f)
        {
            float falloffRange = max(halfW, halfH);
            shapeFactor = 1.0f - saturate(outsideDist / falloffRange);
            shapeFactor = shapeFactor * shapeFactor * shapeFactor;
        }

        float facingFactor = max(0.0f, dot(aL.normal, -L));
        float finalAttenuation = distAttenuation * shapeFactor * facingFactor;

        Lo += CalculatePBRLighting(N, V, L, aL.color.rgb, aL.intensity * finalAttenuation, albedo, metallic, roughness, ao)
            * LoadRTLocalShadow(kRTLocalShadowArea, ai, loadCoord);
    }

    // アンビエント
    // 大気が有効なら空アンビエント、無効ならハーフランバートアンビエント
    float3 ambient = float3(0.0f, 0.0f, 0.0f);
    float3 diffuseIrradiance = float3(0.0f, 0.0f, 0.0f);
    float3 ddgiCascadeWeights = float3(0.0f, 0.0f, 0.0f);
    // レイで求めた物の映り込み。まわりの物の遮りはレイが見ているので、材質の AO だけを掛ける
    float4 reflection = float4(0.0f, 0.0f, 0.0f, 0.0f);
    {
        float reflectionW, reflectionH;
        gRTReflection.GetDimensions(reflectionW, reflectionH);
        if (reflectionW > 1.0f && reflectionH > 1.0f)
        {
            reflection = gRTReflection.Load(loadCoord);
        }
    }
    {
        if (gSkyAmbient.enabled != 0)
        {
            // ===== 空アンビエント（大気散乱由来。Sky Light 相当） =====
            // 大気の Sky-View LUT を SH9 射影した放射照度と、空のキューブマップの映り込みで照らす。
            // 昼は青みがかった環境光・夕方はオレンジ・夜はほぼゼロと時刻に追従する。
            // 太陽の影は掛けない（空の光のさえぎりは AO が受け持つ）
            // DDGI の入れ物の中では拡散を点の値に置き換え、入れ物の端では空の光と混ぜる。
            // 空の映り込みは、拡散が空の光より暗くなった割合で暗くする
            float3 irradiance = EvaluateSkyIrradianceSH9(gSkyIrradianceSH, N);
            float irradianceScale = gSkyAmbient.scale;
            float specularScale = gSkyAmbient.scale;
            if (gDDGILighting.enabled != 0)
            {
                const float4 ddgi = SampleTraceResolutionImage(gDDGIScreen, uint2(loadCoord.xy), worldPos, N);
                if (gDDGILighting.debugView == 2)
                {
                    ddgiCascadeWeights = ddgi.rgb;
                }
                else if (ddgi.a > 0.0f)
                {
                    const float3 skyIrradiance = irradiance * gSkyAmbient.scale;
                    irradiance = DDGIBlendSkyIrradiance(skyIrradiance, ddgi, gDDGILighting.intensity);
                    irradianceScale = 1.0f;
                    specularScale *= DDGISkySpecularOcclusion(irradiance, skyIrradiance);
                }
            }
            diffuseIrradiance = irradiance * irradianceScale;
            ambient = EvaluateSkyAmbientWithReflection(irradiance, irradianceScale, gSkySpecularMap, gSampler,
                specularScale, gSkyAmbient.specularEnabled, N, V, albedo, metallic, roughness, ao, F0,
                reflection, materialAO);
        }
        else
        {
            for (uint hli = 0; hli < gLightCounts.directionalLightCount; ++hli)
            {
                DirectionalLightData hL = gDirectionalLights[hli];
                if (!hL.enabled)
                    continue;
                float3 L = normalize(-hL.direction);

                // アンビエントにもシャドウを適用する。
                // 適用しないとアンビエントが直接光のシャドウを打ち消して影が見えなくなる。
                float ambientShadow = 1.0f;
                if (useRTShadow)
                {
                    // テンポラル蓄積済みのRTシャドウは既に十分滑らかなので、追加ブラーは不要
                    if      (hli == 0) ambientShadow = gRTShadowMask0.Load(loadCoord).r;
                    else if (hli == 1) ambientShadow = gRTShadowMask1.Load(loadCoord).r;
                    else if (hli == 2) ambientShadow = gRTShadowMask2.Load(loadCoord).r;
                    else               ambientShadow = gRTShadowMask3.Load(loadCoord).r;
                }
                ambientShadow = ApplyShadowLightFloor(ambientShadow);

                ambient += CalculateHalfLambertAmbient(N, L, hL.color.rgb, hL.intensity, albedo, metallic, ao) * ambientShadow;
            }
            ambient += EnvironmentSpecular(reflection.rgb * materialAO, F0, roughness, saturate(dot(N, V))) * reflection.a;
        }

        // 水中では空のアンビエントも水柱を通過して届くため Beer–Lambert で減衰させる
        // （下向き拡散光の平均光路 ≈ 鉛直水深の近似）。深いほど赤から失われ青緑へ転ぶ。
        ambient *= underwaterAmbientT;
    }

    // HDR値をそのまま出力（トーンマッピングはポストエフェクトチェーンで適用）
    // 合成式の物理的根拠（×kD×albedo/PI・水上影の引き継ぎ）は UnderwaterLighting.hlsli を参照。
    float3 waterCaustics = 0.0f.xxx;
    if (hasWaterCaustics)
    {
        if (gWaterCausticsDebug.waterVolumeEnabled != 0)
        {
            float causticsShadow = 1.0f;
            if (useRTShadow)
            {
                causticsShadow = gRTShadowMask0.Load(loadCoord).r;
            }
            waterCaustics = CompositeUnderwaterCaustics(
                waterCausticsSample.rgb, albedo, F0, metallic, causticsShadow);
            // 置き換えたメインライトの直接光と同じ雲の影を掛ける
            if (useCloudShadow && gLightCounts.directionalLightCount > 0 && gDirectionalLights[0].enabled)
            {
                const float3 mainLightL = normalize(-gDirectionalLights[0].direction);
                const float cloudShadow = SampleCloudShadow(
                    gCloudShadowMap, gSampler, worldPos, mainLightL, gCloudShadow);
                waterCaustics *= lerp(1.0f, cloudShadow, gCloudShadow.sceneStrength);
            }
        }
        else
        {
            // レガシー合成（スクリーンスペース版バックエンド等、置換モード外）
            waterCaustics = CompositeLegacyCaustics(waterCausticsSample.rgb, albedo, ao, metallic);
        }
    }

    // ===== 波打ち際アーティファクトの切り分け用可視化（モード 3/4）=====
    // 「水中ライティング置換」が絡む値なので、GBuffer が揃った最後で評価する
    // （モード 1/2 は生のコースティクス入力なのでシェーダー冒頭で処理している）。
    {
        bool debugHandled = false;
        const float4 debugColor = BuildUnderwaterDebugColor(
            gWaterCausticsDebug.debugViewMode,
            underwater,
            waterCausticsSample,
            replacedMainLight,
            waterCaustics,
            debugHandled);
        if (debugHandled)
        {
            output.color = debugColor;
            return output;
        }
    }

    // 白い面が環境光の拡散で受ける明るさだけを出す（DDGI の照り返しを確かめる表示）
    if (gDDGILighting.debugView == 1)
    {
        output.color = float4(diffuseIrradiance, 1.0f);
        return output;
    }
    // 読んでいる段を色で出す（段 0 = 赤・段 1 = 緑・段 2 = 青・どの段の外 = 灰色。明るさは空の光の拡散）
    if (gDDGILighting.debugView == 2)
    {
        const float outside = saturate(1.0f - dot(ddgiCascadeWeights, float3(1.0f, 1.0f, 1.0f)));
        const float3 tint = ddgiCascadeWeights.x * float3(1.0f, 0.25f, 0.25f)
            + ddgiCascadeWeights.y * float3(0.25f, 1.0f, 0.25f)
            + ddgiCascadeWeights.z * float3(0.25f, 0.25f, 1.0f)
            + outside * float3(0.5f, 0.5f, 0.5f);
        const float luminance = dot(diffuseIrradiance, float3(0.2126f, 0.7152f, 0.0722f));
        output.color = float4(tint * (0.05f + luminance), 1.0f);
        return output;
    }

    float3 color = Lo + ambient + emissive + waterCaustics;
    output.color = float4(color, 1.0f);

    return output;
}
