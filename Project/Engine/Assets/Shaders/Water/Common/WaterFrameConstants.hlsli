// ============================================================
// 水面フレーム定数バッファ（b5）の唯一の HLSL 宣言
// ------------------------------------------------------------
// 以前は Water.PS / Water.VS / FFTWater.VS の 3 本に同じ cbuffer が
// 手書き複製されており、VS 側 2 本はフィールド名まで食い違っていた
// （PS の gAerialPerspectiveEnabled / gSkyEnvReflectionEnabled の位置が
// VS では float2 gDebugPadding。サイズが偶然一致していただけ）。
// フィールドの追加・変更は必ずこのファイルと C++ 側
// WaterSurfaceTypes.h の WaterFrameConstants（static_assert 群つき）の
// 2 箇所だけを同時に編集すること。
// ============================================================
#ifndef WATER_FRAME_CONSTANTS_INCLUDED
#define WATER_FRAME_CONSTANTS_INCLUDED

// WaterShaderResourceBinder が b5 にバインドする。
// C++ 側の対応構造体: WaterFrameConstants（WaterSurfaceTypes.h）
cbuffer WaterFrameConstants : register(b5)
{
    int gReflectionEnabled; // 1 = 反射テクスチャ有効，0 = IBL フォールバック
    float gFresnelReflectanceScale; // Fresnel 反射率スケール
    float gFresnelBaseReflectance; // 正面入射時の反射率（F0）

    // ---- Depth Fade ----
    int gDepthFadeEnabled; // 1 = Depth Fade 有効
    int gDepthFadeDebugEnabled; // 1 = 水深デバッグ表示
    float gDepthFadeDebugScale; // 水深デバッグ表示倍率
    // 空アンビエントの輝度単位 → サーフェス光単位の変換係数（AtmosphereManager::GetSkyAmbientScale と同値）
    float gSkyAmbientScale;
    // 1 = 大気散乱の Sky Irradiance SH を天空光として使う（大気アクティブ＋SH生成済みのシーンのみ）
    int gSkyAmbientEnabled;

    // ---- 水の光学特性（波長依存 Beer-Lambert）----
    // 水の色は shallow/deep の色指定ではなく、吸収・散乱係数と光源から導出する。
    // 赤 > 緑 > 青 の順に吸収が強いことが「水が青い」物理の本体。
    float3 gAbsorptionCoeff; // 吸収係数 σa [1/m]（RGB 波長別）
    float gWaterRefractiveIndex; // 水の屈折率（空気 1 に対する比）
    float3 gScatteringCoeff; // 散乱係数 σs [1/m]（RGB 波長別）
    float gFineWaveMeanSquareSlope; // カスケードより細かい波（さざ波）の平均二乗傾斜（ラフネスへ足す）

    // ---- デバッグ表示 ----
    uint gDepthDebugViewMode;
    // FFT Ocean 使用時、頂点解像度に依存しないピクセル単位の法線マップ再サンプリングを行うか
    int gUseFFTOceanNormalMap;
    // 大気散乱の空気遠近感を水面へ適用するか（大気アクティブなシーンでのみ 1）
    int gAerialPerspectiveEnabled;
    // 空スペキュラキューブマップで平面反射へ雲を合成するか（大気アクティブ＋生成済みのみ 1）
    int gSkyEnvReflectionEnabled;

    // ---- 描画カメラのクリップ距離（LinearizeDepth 用）----
    // C++ 側 WaterFrameConstants::cameraNearZ / cameraFarZ と一致させること。
    // ここをハードコードしてはいけない（エディタ保存カメラは far=100000 で、
    // 既定 1000 と食い違うと水柱厚さが数十%狂う）。
    float gCameraNearZ;
    float gCameraFarZ;
    // 1 = RT 屈折（gRTWaterRefractionColor）を読む。0 の水面はどの画素もヒットなしとして扱う
    int gRTRefractionEnabled;
    // 1 = 水面の日向率テクスチャ（gWaterSunVisibility）をメインライトの項へ掛ける
    int gSunVisibilityEnabled;

    // ---- 泡（whitecap）。FFTOcean 専用（Gerstner はヤコビアンを持たない）----
    int gFoamEnabled;      // 1 = 泡合成を行う
    float gFoamBias;       // 砕けるしきい値（合成 detJ がこれ未満で泡。WaterWhitecapFoam が較正する）
    float gFoamGain;       // しきい値からの立ち上がり勾配（WaterWhitecapFoam が較正する）
    float gFoamOpacity;    // 泡レイヤの不透明度（1.0 の白ベタは禁止・水面下の情報を残す）
    float3 gFoamCascadeWeights; // カスケード別の勾配寄与（無重みは31mカスケードが支配して飽和する）
    // 泡の寿命 τ [s]。PS では未使用（FFTOceanFoamAccumulate.CS が使う）。
    // WaterRenderFeature が毎フレーム FFTOceanManager::SetFoamSettings へ転送する。
    float gFoamDecaySeconds;

    // ---- 海底の高さ（カメラの周りの範囲を RT で真上から測ったもの。gWaterSeabedHeight）----
    float2 gSeabedOriginXZ; // 範囲の XZ の最小の角 [m]
    float gSeabedInvSize;   // 範囲の一辺の長さの逆数 [1/m]
    int gSeabedEnabled;     // 1 = 範囲の中の岸の泡の水深を海底の高さから求める

    // ---- 岸の泡（WaterShoreFoamPass が進めたもの。gWaterShoreFoam・範囲は海底の高さと同じ）----
    int gShoreFoamEnabled;  // 1 = 範囲の中の岸の泡を gWaterShoreFoam から読む
    // 波群エンベロープの位相のずれ [rad]（ComputeFFTWaveGroupEnvelope。FFTWater.VS も読む）
    float3 gWaveGroupPhase;

    // 白波の泡が風下へ流れた距離 [m]（WaterWhitecapFoam::ComputeDriftOffset）
    float2 gFoamDriftOffsetXZ;
    // 白波の泡の模様を風の向きに伸ばす軸（風下 × √(1 − 1/伸び率)。WaterWhitecapFoam::ComputeStretchAxis）
    float2 gFoamStretchAxis;

    // ---- 水面メッシュの粗い格子（岸の細かい格子の端を粗い格子の形へ寄せるのに使う）----
    float2 gMeshGridOriginXZ; // 粗い格子の XZ の最小の角 [m]
    float2 gMeshCellSizeXZ;   // 粗い格子の 1 マスの幅 [m]

    // ---- 岸の細かい格子（範囲は海底の高さと同じ。WaterShoreMesh.hlsli）----
    int gShoreMeshEnabled;        // 1 = 範囲の中を岸の細かい格子で描き、粗い格子は範囲の中を描かない
    float gShoreMeshBlendWidth;   // 範囲の端から内側へ、粗い格子の形から岸の格子の形へ移す幅 [m]
    float gShoreMeshCellSize;     // 岸の格子の 1 マスの幅 [m]
    // ---- 潮 ----
    float gTideHeight;            // 潮で水面をトランスフォームの高さから上下させる量 [m]

    // ---- 海の範囲マップ（gWaterSeaMap。WaterSeaMap.hlsli）----
    float2 gSeaMapOriginXZ;       // 地図の範囲の XZ の最小の角 [m]
    float gSeaMapTexelsPerMeter;  // 1 m あたりのテクセル数
    int gSeaMapEnabled;           // 1 = 波の変位を水深と上の物までの高さで弱める
    uint2 gSeaMapResolution;      // 地図の X・Z のテクセル数
    float gSeaMapDepthOffset;     // 今の水面の高さ − 測ったときの水面の高さ [m]
    float gPixelFootprintScale;   // 泡の模様と法線の細かさを決める、1 画素の幅に掛ける値（超解像で小さく描くと 1 より小さい）

    // ---- 白波の残りの泡の格子（gFFTOceanFoam。SampleWhitecapResidue）----
    float4 gFoamResidueOriginsXZ;    // 段ごとの XZ の最小の角 [m]（xy = 近く・zw = 遠く。風下へ流した座標）
    float2 gFoamResidueInvSizes;     // 段ごとの一辺の長さの逆数 [1/m]（x = 近く・y = 遠く）
    float gFoamResidueMeanCoverage;  // 遠くの段より外で使う、残りの泡の被覆率の平均
    float gFoamPatternTime;          // 泡の模様を動かす時刻 [s]（FFT の時刻を kFoamPatternPeriodSeconds で巻き戻したもの）

    // ---- 水面メッシュの範囲（岸の細かい格子の頂点をこの範囲へ寄せる。WaterShoreMesh.hlsli）----
    float2 gMeshGridSizeXZ;   // 粗い格子の XZ の一辺の長さ [m]（最小の角は gMeshGridOriginXZ）
    float gShoreRunupTime;    // 浜の遡上の時刻 [s]（WaterShoreRunup.hlsli）
    float gShoreRunupHeight;  // 浜を駆け上がる勢いの高さの平均 [m]（急な浜で届く高さ。0 = 遡上なし）

    // ---- 水の波紋の格子（gWaterRipple。WaterRippleGrid.hlsli）----
    float4 gRippleOriginsXZ01;   // 段 0・段 1 の XZ の最小の角 [m]（xy = 段 0・zw = 段 1）
    float2 gRippleOrigin2XZ;     // 段 2 の XZ の最小の角 [m]
    float gRippleStrength;       // 波紋の高さと傾きに掛ける倍率
    int gRippleEnabled;          // 1 = gWaterRipple を読む
    float3 gRippleInvSizes;      // 段ごとの一辺の長さの逆数 [1/m]（0 の段は読まない）
    float gShoreWaveHeight;     // 沖から寄せる波の、水深 12m での高さの平均 [m]（0 = 寄せる波なし。WaterShoreRunup.hlsli）

    // ---- 物がかき回した所の泡の格子（gWaterObjectFoam・gWaterObjectFoamFlow）----
    float2 gObjectFoamOriginXZ;      // 格子の XZ の最小の角 [m]（FFT の水なら参照格子の座標）
    float gObjectFoamInvSize;        // 格子の一辺の長さの逆数 [1/m]
    int gObjectFoamEnabled;          // 1 = gWaterObjectFoam を読む
    float2 gObjectFoamDriftOffsetXZ; // 物の泡が風下へ流れた距離 [m]（模様を泡と一緒に動かす）
    float gObjectFoamFlowTime;       // 物の泡の模様を流れでずらす時刻 [s]（kObjectFoamFlowTimePeriod で巻き戻す）
    int gFoamPatternMode;            // 泡の模様: 0 = ボロノイの網目・1 = 泡の模様の画像（gWaterFoamNet・gWaterFoamGrain）

    // ---- 岸の細かい格子の外を囲む輪（WaterShoreMesh.hlsli。輪 k の 1 マスと一辺の長さは岸の格子の 2^k 倍）----
    float4 gMeshRingOriginsXZ01;     // 輪 1・輪 2 の XZ の最小の角 [m]
    float4 gMeshRingOriginsXZ23;     // 輪 3・輪 4 の XZ の最小の角 [m]
    uint gMeshRingCount;             // 描く輪の数（0 = 輪なし）
    // 海の範囲マップで波を弱めるときの、カスケードごとの有義波高 [m]（x = カスケード 0 の長い波・z = カスケード 2 の短い波。Gerstner は x だけ）
    float3 gSeaMapCascadeWaveHeights;
};

#endif // WATER_FRAME_CONSTANTS_INCLUDED
