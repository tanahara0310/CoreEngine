// ============================================================
// DXR レイトレーシングシャドウシェーダー
// TLAS に対してシャドウレイを飛ばし、遮蔽結果を UAV テクスチャに書き込む
// ============================================================

#include "../Include/Common/DepthReconstruction.hlsli"
#include "../Include/Common/ShaderMath.hlsli" // PI / TWO_PI
#include "../Include/Common/Sampling.hlsli" // PcgHash / R2SequenceFixed / SampleRotation
#include "../Include/RayTracing/RTTrace.hlsli" // RayQuery と材質の表

// 出力: R = シャドウ値（0=影, 1=光）, G = このピクセルに撃ったレイ本数。
// トレース解像度（ハーフ解像度時はフルの半分）。
// レイ本数はピクセルごとに変わる（ペナンブラ適応サンプリング）ため、
// テンポラルパスが分散を正しく見積もれるように本数も一緒に出力する。
RWTexture2D<float2> gShadowOutput : register(u0);

// TLAS
RaytracingAccelerationStructure gScene : register(t0);

// G-Buffer: 深度（WorldPosition ターゲット廃止に伴い深度から復元する）
Texture2D<float> gSceneDepth : register(t1);

// G-Buffer: 法線（セルフシャドウバイアス用）
Texture2D<float4> gNormalRoughness : register(t2);

// 前フレームのテンポラル履歴（RTDenoiseTemporal.CS.hlsl 出力。x=シャドウ値, z=蓄積N）
// ペナンブラ適応サンプリングの判定に使う。再投影はせず同座標を読む
// （カメラが動いた直後は判定が 1 フレームずれるだけで実害がない）。
Texture2D<float4> gShadowHistory : register(t3);

// ライト方向 + ソフトシャドウ + 解像度パラメータ
// C++ 側 ShadowRayConstants 構造体と厳密にレイアウトを合わせること
// 注意: この cbuffer は全てスカラーで構成する。float2/float3 や配列を混ぜると
// 16 バイト境界への切り上げが入り、gInvViewProj のオフセットが C++ 側とずれる
// （2026-07-25 に影が全消失した原因がこれ）。
cbuffer ShadowRayConstants : register(b0)
{
    float3 gLightDirection; // 正規化済み。平行光源・スポットは光の進む向き（光源→シーン）、エリアは発光面の法線
    float gShadowBias; // シャドウバイアス
    float gMaxRayDistance; // レイの最大距離（平行光源）
    float gLightRadius; // ペナンブラ幅：平行光源は角半径 [rad]、点光源・スポットは光る球の半径 [m]
    int gSoftShadowSamples; // ソフトシャドウのサンプル数（1=ハードシャドウ）
    uint gFrameIndex; // フレームカウンタ（ノイズのテンポラル変化用）
    float gScreenWidth; // フル解像度の幅（ピクセル）
    float gScreenHeight; // フル解像度の高さ（ピクセル）
    int gTraceOffsetX; // ハーフ解像度時の 2x2 サンプル位置（フレームごとに巡回）
    int gTraceOffsetY;
    int gTraceScale; // 1 = フル解像度 / 2 = ハーフ解像度
    int gPenumbraSamples; // ペナンブラ（影の縁）で使うレイ本数（適応サンプリング）
    int gHistoryValid; // 履歴テクスチャが有効なら 1（初回フレームは 0）
    int gWhiteNoise; // 1 = 画素とフレームと本数のどれとも関わりの無い乱数で撃つ（ざらつき取りを DLSS に任せるとき）
    float4x4 gInvViewProj; // WorldPosition ターゲット廃止に伴う深度復元用
    // 水面（水中の受光点は、屈折して届く光が水面へ入る点から光源へ向けて調べる）
    float gWaterHeight; // 平らな水面の高さ
    float gWaterRefractiveIndex; // 水の屈折率
    float gWaterRegionCenterX; // 水域の中心（XZ）
    float gWaterRegionCenterZ;
    float gWaterRegionHalfExtentX; // 水域の半径（XZ）
    float gWaterRegionHalfExtentZ;
    int gWaterEnabled; // 1 なら水中の受光点を屈折した経路で調べる
    int gOffsetAlongFace; // 1 = レイの始点を、深度から求めた面の向きへずらす / 0 = G バッファの法線の向きへずらす
    // 材質の表（kRTHitNoTexture = アルファを調べず、どの物も不透明として当てる）
    uint gHitInstanceTableIndex;
    uint gHitSubMeshTableIndex;
    uint gPad4_;
    uint gPad5_;
    // 点光源・スポット・エリア（平行光源では使わない）
    int gLightType; // 0 = 平行光源 / 1 = 点光源 / 2 = スポット / 3 = エリア
    float gLightPositionX; // 光源の位置
    float gLightPositionY;
    float gLightPositionZ;
    float gLightRange; // 届く距離 [m]
    float gSpotCosOuterCone; // スポットの外角の余弦
    float gAreaHalfWidth; // エリアの発光面の半分の幅 [m]
    float gAreaHalfHeight; // エリアの発光面の半分の高さ [m]
    float gAreaRightX; // エリアの発光面の右向き
    float gAreaRightY;
    float gAreaRightZ;
    float gPad6_;
    float gAreaUpX; // エリアの発光面の上向き
    float gAreaUpY;
    float gAreaUpZ;
    float gPad7_;
};

static const int kLightTypeDirectional = 0;
static const int kLightTypeSpot = 2;
static const int kLightTypeArea = 3;

/// @brief 法線と面の向きの一致（余弦）がこの幅の下の端より小さい面（草の葉など）は、法線の向きへ始点をずらす
static const float2 kFaceAgreement = float2(0.5f, 0.8f);

// ============================================================
// ソフトシャドウ用ユーティリティ
// ============================================================

/// @brief dir を中心軸としたコーン内でランダム方向をサンプリング
/// @param dir       コーンの中心軸（正規化済み）
/// @param coneAngle コーンの半頂角（ラジアン）
/// @param r1, r2    [0,1) 一様乱数 2 つ
float3 SampleConeDirection(float3 dir, float coneAngle, float r1, float r2)
{
    // コーン内の cosθ を一様サンプリング
    float cosMax = cos(coneAngle);
    float cosTheta = r1 * (1.0f - cosMax) + cosMax;
    float sinTheta = sqrt(max(0.0f, 1.0f - cosTheta * cosTheta));
    float phi = r2 * TWO_PI;

    // ローカル座標
    float lx = sinTheta * cos(phi);
    float ly = sinTheta * sin(phi);
    float lz = cosTheta;

    // dir を Z 軸とするフレームを構築
    float3 up = (abs(dir.y) < 0.99f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    float3 tangent = normalize(cross(up, dir));
    float3 bitan = cross(dir, tangent);

    return normalize(lx * tangent + ly * bitan + lz * dir);
}

/// @brief axis に垂直な半径 radius の円板の上に一様に散らした点の、中心からのずれ
/// @param r1, r2 [0,1) 一様乱数 2 つ
float3 SampleDiskOffset(float3 axis, float radius, float r1, float r2)
{
    float r = radius * sqrt(r1);
    float phi = r2 * TWO_PI;
    float3 up = (abs(axis.y) < 0.99f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    float3 tangent = normalize(cross(up, axis));
    float3 bitan = cross(axis, tangent);
    return (tangent * cos(phi) + bitan * sin(phi)) * r;
}

/// @brief 水中の受光点へ屈折して届く光が、平らな水面へ入る点を求める
/// @param worldPos   受光点
/// @param toLight    受光点から光源へ向かう方向（空気中）
/// @param entryPoint 水面上の入射点
/// @return 受光点が水域の水面より下にあり、光が水面の上から来るとき true
bool TryFindWaterEntryPoint(float3 worldPos, float3 toLight, out float3 entryPoint)
{
    entryPoint = worldPos;
    if (gWaterEnabled == 0 || toLight.y <= 0.0f || worldPos.y >= gWaterHeight)
    {
        return false;
    }
    const float2 offset = abs(worldPos.xz - float2(gWaterRegionCenterX, gWaterRegionCenterZ));
    if (any(offset > float2(gWaterRegionHalfExtentX, gWaterRegionHalfExtentZ)))
    {
        return false;
    }

    // スネルの法則で水中の光の向きを求める（水平成分が 1/n 倍になる）
    const float2 horizontal = toLight.xz / max(gWaterRefractiveIndex, 1.0f);
    const float vertical = sqrt(saturate(1.0f - dot(horizontal, horizontal)));
    const float travel = (gWaterHeight - worldPos.y) / max(vertical, 1.0e-4f);
    entryPoint = float3(
        worldPos.x + horizontal.x * travel,
        gWaterHeight,
        worldPos.z + horizontal.y * travel);
    return true;
}

// ============================================================
// Ray Generation シェーダー：生シャドウ値を出力するのみ。
// テンポラル蓄積は RTDenoiseTemporal.CS.hlsl で行う。
// ============================================================
[shader("raygeneration")]
void RTShadowRayGen()
{
    uint2 launchIndex = DispatchRaysIndex().xy;
    RTRecordBeginPixel(launchIndex, uint(gTraceScale));

    // ハーフ解像度時は、トレース座標に対応するフル解像度ピクセルを選ぶ。
    // オフセットはフレームごとに 2x2 を巡回するので、テンポラル蓄積が
    // 4 フレームで全サブピクセルの情報を回収する。
    int2 fullCoord = int2(launchIndex) * gTraceScale + int2(gTraceOffsetX, gTraceOffsetY);
    fullCoord = min(fullCoord, int2(int(gScreenWidth) - 1, int(gScreenHeight) - 1));

    // G-Buffer から深度を読み取り、ワールド座標を復元する
    float ndcDepth = gSceneDepth.Load(int3(fullCoord, 0));

    // 背景ピクセルはスキップ → 影なし（1.0）
    if (IsBackgroundDepth(ndcDepth))
    {
        gShadowOutput[launchIndex] = float2(1.0f, 1.0f);
        return;
    }

    float2 screenUV = (float2(fullCoord) + 0.5f.xx) / float2(gScreenWidth, gScreenHeight);
    float3 worldPos = ReconstructWorldPosition(ScreenUVToNDC(screenUV), ndcDepth, gInvViewProj);

    // G-Buffer から法線を読み取り（セルフシャドウ防止用）
    float4 normalSample = gNormalRoughness.Load(int3(fullCoord, 0));
    float3 N = normalize(normalSample.rgb * 2.0f - 1.0f);

    // 光源へ向かう方向。点光源・スポット・エリアは光源の中心（エリアは発光面の最も近い点）へ向ける
    const bool isLocalLight = (gLightType != kLightTypeDirectional);
    const float3 lightPosition = float3(gLightPositionX, gLightPositionY, gLightPositionZ);
    const float3 areaRight = float3(gAreaRightX, gAreaRightY, gAreaRightZ);
    const float3 areaUp = float3(gAreaUpX, gAreaUpY, gAreaUpZ);
    float3 rayDir = normalize(-gLightDirection);
    if (isLocalLight)
    {
        float3 target = lightPosition;
        if (gLightType == kLightTypeArea)
        {
            const float3 offset = worldPos - lightPosition;
            target += areaRight * clamp(dot(offset, areaRight), -gAreaHalfWidth, gAreaHalfWidth)
                    + areaUp * clamp(dot(offset, areaUp), -gAreaHalfHeight, gAreaHalfHeight);
        }
        const float3 toTarget = target - worldPos;
        const float targetDistance = length(toTarget);
        rayDir = toTarget / max(targetDistance, 1.0e-4f);

        // DeferredLighting がこのライトで照らさない画素（届く距離の外・裏向き・スポットのコーンの外・
        // エリアの発光面の裏）は、レイを撃たずに「光・0 本」を返す。後段は 0 本の画素を蓄積しない
        bool lit = (targetDistance < gLightRange) && (dot(N, rayDir) > 0.0f);
        if (gLightType == kLightTypeSpot)
        {
            lit = lit && (dot(-rayDir, gLightDirection) >= gSpotCosOuterCone);
        }
        else if (gLightType == kLightTypeArea)
        {
            lit = lit && (dot(worldPos - lightPosition, gLightDirection) > 0.0f);
        }
        if (!lit)
        {
            gShadowOutput[launchIndex] = float2(1.0f, 0.0f);
            return;
        }
    }

    // ===== セルフシャドウ防止バイアス（深度復元の誤差に追従させる） =====
    // ワールド座標は深度バッファ（D24_UNORM）から復元しているため、深度 1 コード分の
    // 量子化がワールド空間では「カメラからの距離の 2 乗」に比例した誤差に拡大される
    // （near=0.1 / far=100000 の構成では 500m 先で約 0.15m）。固定値 0.05 のままだと
    // 数百メートル先で誤差がバイアスを上回り、レイが自分の面の内側から始まって
    // 即座に自己交差する＝モデル全体が真っ黒になる。カメラが動くと量子化コードが
    // 変わるたびに交差する/しないが切り替わるため「移動中だけチカチカ」する。
    // 誤差量は解析式ではなく実際に 1 コードずらして復元した差分で測る（near/far 非依存）。
    const float kDepthQuantum = 1.0f / 16777216.0f; // D24_UNORM の 1 コード
    float3 worldPosQuantized = ReconstructWorldPosition(
        ScreenUVToNDC(screenUV), max(ndcDepth - kDepthQuantum, 0.0f), gInvViewProj);
    float depthPrecisionError = length(worldPos - worldPosQuantized);

    // 受光点で 1 画素が覆う幅（面の向きの誤差と、アルファで抜ける所のテクスチャのミップの選択に使う）
    const float2 neighborUV = screenUV + float2(float(gTraceScale) / gScreenWidth, 0.0f);
    const float pixelFootprint = length(
        ReconstructWorldPosition(ScreenUVToNDC(neighborUV), ndcDepth, gInvViewProj) - worldPos);

    // レイの始点をずらす向き
    float3 offsetNormal = N;
    if (gOffsetAlongFace != 0)
    {
        const float3 nearPos = ReconstructWorldPosition(ScreenUVToNDC(screenUV), 0.0f, gInvViewProj);
        const float tolerance =
            0.002f + 2.0f * depthPrecisionError * float(gTraceScale) / max(pixelFootprint, 1.0e-6f);
        const float3 faceNormal = ReconstructFaceNormal(gSceneDepth, fullCoord, ndcDepth, worldPos, N,
            normalize(nearPos - worldPos), tolerance, float2(gScreenWidth, gScreenHeight), gInvViewProj);
        offsetNormal = normalize(
            lerp(N, faceNormal, smoothstep(kFaceAgreement.x, kFaceAgreement.y, dot(N, faceNormal))));
    }

    // かすめ角では法線方向のオフセットが実効的に薄くなるので傾斜スケールを掛ける
    float NdotL = saturate(dot(offsetNormal, rayDir));
    float slopeScale = clamp(1.0f / max(NdotL, 0.15f), 1.0f, 6.0f);
    float bias = max(gShadowBias, depthPrecisionError * 4.0f) * slopeScale;

    // 法線方向 + ライト方向のバイアスでセルフシャドウを防止
    float3 origin = worldPos + offsetNormal * bias + rayDir * bias * 0.5f;

    // 水中の受光点は、水面の入射点から光源へ向けて水より上の遮蔽だけを調べる。
    // 水中の区間の遮蔽は RT コースティクスが屈折した経路で調べる
    float3 waterEntryPoint;
    if (TryFindWaterEntryPoint(worldPos, rayDir, waterEntryPoint))
    {
        origin = waterEntryPoint;
    }

    // ソフトシャドウ：コーン内ジッターレイの平均（N=1 はバイナリ）
    static const int kMaxSamples = 16;
    int   numSamples = clamp(gSoftShadowSamples, 1, kMaxSamples);

    // ===== ペナンブラ適応サンプリング =====
    //   1spp の分散 p(1-p) が問題になるのは影の縁（0<p<1）だけで、本影と日向は
    //   毎フレーム同じ値が返るのでレイ 1 本で十分。前フレームの蓄積結果を見て、
    //   「縁である」か「まだ蓄積が浅い」ピクセルだけレイ本数を増やす。
    //   コストは縁の面積ぶんしか増えないのに、縁のノイズの標準偏差は 1/sqrt(本数) になる。
    if (gHistoryValid != 0)
    {
        float4 history = gShadowHistory.Load(int3(launchIndex, 0));
        bool uncertain = (history.x > 0.02f && history.x < 0.98f) // ペナンブラの中
                      || (history.z < 8.0f);                      // 蓄積が浅い（出現直後）
        if (uncertain)
        {
            numSamples = clamp(max(numSamples, gPenumbraSamples), 1, kMaxSamples);
        }
    }

    const RTSceneTables tables = MakeRTSceneTables(gHitInstanceTableIndex, gHitSubMeshTableIndex);

    float shadowSum = 0.0f;

    // 時間方向は R2 列で層化し、空間方向はピクセル固有の回転で無相関にする。
    // 旧実装は「ピクセル座標とフレーム番号を混ぜたハッシュ」＝完全なホワイトノイズで、
    // 蓄積 N フレームぶんのサンプルが偏って固まりやすく収束が遅かった。
    // 列の番号はフレームごとに kMaxSamples 個ずつ割り当て、本数が変わっても前のフレームと重ねない
    uint2 rotation = SampleRotation(launchIndex);

    [loop]
    for (int s = 0; s < numSamples; ++s)
    {
        uint2 fixedPoint;
        if (gWhiteNoise != 0)
        {
            fixedPoint = WhiteNoiseFixed(launchIndex, gFrameIndex * uint(kMaxSamples) + uint(s));
        }
        else
        {
            fixedPoint = R2SequenceFixed(gFrameIndex * uint(kMaxSamples) + uint(s)) + rotation;
        }
        float r1 = float(fixedPoint.x) * (1.0f / 4294967296.0f);
        float r2 = float(fixedPoint.y) * (1.0f / 4294967296.0f);

        RayDesc ray;
        ray.Origin = origin;
        ray.TMin = 0.001f;
        if (isLocalLight)
        {
            // 光る球（点光源・スポット）か発光面（エリア）の上の 1 点へ向け、その点の手前で止める
            float3 samplePoint = lightPosition;
            if (gLightType == kLightTypeArea)
            {
                samplePoint += areaRight * ((r1 * 2.0f - 1.0f) * gAreaHalfWidth)
                             + areaUp * ((r2 * 2.0f - 1.0f) * gAreaHalfHeight);
            }
            else if (gLightRadius > 0.0f)
            {
                samplePoint += SampleDiskOffset(rayDir, gLightRadius, r1, r2);
            }
            const float3 toSample = samplePoint - origin;
            const float sampleDistance = length(toSample);
            ray.Direction = toSample / max(sampleDistance, 1.0e-4f);
            ray.TMax = max(sampleDistance - 0.01f, ray.TMin);
        }
        else
        {
            ray.Direction = (gLightRadius > 0.0f)
                ? SampleConeDirection(rayDir, gLightRadius, r1, r2)
                : rayDir;
            ray.TMax = gMaxRayDistance;
        }

        // 最初の当たりで止める。葉などアルファで抜ける所は通す
        shadowSum += TraceRTOcclusion(gScene, tables, ray, kRTInstanceMaskShadowCaster, pixelFootprint, 0.0f)
            ? 0.0f : 1.0f;
    }

    // 生値とレイ本数を出力（履歴参照は Temporal パスで行う）
    gShadowOutput[launchIndex] = float2(shadowSum / float(numSamples), float(numSamples));
}
