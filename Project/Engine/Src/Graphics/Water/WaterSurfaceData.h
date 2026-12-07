#pragma once

#include "Graphics/Water/Surface/WaterSurfaceTypes.h"
#include "Graphics/Water/Wave/WaterWaveModelType.h"

#include <d3d12.h>

namespace CoreEngine
{
    static constexpr uint32_t kMaxWaterSurfaceWaveCount = kMaxWaterWaveCount;

    // 波 1 本分のパラメータは WaveParams（WaterSurfaceTypes.h）に一本化した。
    // 以前はここに同一レイアウト 32B の WaterWaveParam が重複定義されていた。
    using WaterWaveParam = ::WaveParams;

    /// @brief 海の範囲マップ（WaterSeaMapRayTracingManager が水面の範囲全体を測った地図）の結線
    /// @details 地図は (水深, 上の物までの高さ, 粗い格子用の水深, 粗い格子用の上の物までの高さ) [m]。
    ///          波の変位をこの 2 つの高さで弱める（WaterSeaMap.hlsli）
    struct WaterSeaMapBinding {
        uint32_t srvHeapIndex = 0;          ///< 地図の SRV のシェーダー可視ヒープの中の番号（RT が ResourceDescriptorHeap で引く）
        uint32_t resolution[2] = { 0, 0 };  ///< 地図の X・Z のテクセル数（0 なら地図なし）
        float originXZ[2] = { 0.0f, 0.0f }; ///< 地図の範囲の XZ の最小の角 [m]
        float texelsPerMeter = 0.0f;        ///< 1 m あたりのテクセル数
        float depthOffset = 0.0f;           ///< 今の水面の高さ − 測ったときの水面の高さ [m]
        float cascadeWaveHeights[3] = { 0.0f, 0.0f, 0.0f }; ///< カスケードごとの有義波高 [m]（WaterWaveModel::ComputeCascadeWaveHeights）
        uint32_t hasOpenSea = 0;            ///< 1 = 沖（水深 12m 以上の海）がある
    };

    /// @brief 水の波紋の格子（WaterRippleSimulation）の結線
    /// @details 面は段ごとに (高さ, ∂h/∂x, ∂h/∂z, 0)（WaterRippleGrid.hlsli）
    struct WaterRippleBinding {
        uint32_t srvHeapIndex = 0;             ///< 面の SRV のシェーダー可視ヒープの中の番号（RT が ResourceDescriptorHeap で引く）
        uint32_t enabled = 0;                  ///< 1 = どれかの段に波紋がある
        float originsXZ[3][2] = {};            ///< 段ごとの XZ の最小の角 [m]
        float invSizes[3] = {};                ///< 段ごとの一辺の長さの逆数 [1/m]（0 の段は読まない）
        float strength = 0.0f;                 ///< 傾きに掛ける倍率（水面の値）
    };

    /// @brief 物がかき回した所の泡の格子（WaterObjectFoam）の結線
    /// @details 泡は (水面の泡 F, 水の中の気泡 B, 模様を動かす速さ vx, vz [m/s])、流れは (ux, uz) [m/s]
    struct WaterObjectFoamBinding {
        D3D12_GPU_DESCRIPTOR_HANDLE foamSRV{}; ///< 泡の SRV（直近に書き終わった側）
        D3D12_GPU_DESCRIPTOR_HANDLE flowSRV{}; ///< 流れの SRV（直近に書き終わった側）
        uint32_t enabled = 0;                  ///< 1 = 格子に泡か流れがある
        float originXZ[2] = { 0.0f, 0.0f };    ///< 格子の XZ の最小の角 [m]（FFT の水なら参照格子の座標）
        float invSize = 0.0f;                  ///< 格子の一辺の長さの逆数 [1/m]
        float driftOffsetXZ[2] = { 0.0f, 0.0f }; ///< 泡が風下へ流れた距離 [m]（模様を泡と一緒に動かす）
        float flowTime = 0.0f;                   ///< 模様を流れでずらす時刻 [s]（WaterObjectFoam::kFlowTimePeriodSeconds で巻き戻す）
    };

    /// @brief FFT の海の波面のテクスチャと傾きの大きさ（FFTOceanWaveModel が書く）
    /// @details FFT の海で描いていないときは enabled = 0 のまま
    struct WaterFFTOceanInput {
        D3D12_GPU_DESCRIPTOR_HANDLE displacementSRV{};
        D3D12_GPU_DESCRIPTOR_HANDLE normalSRV{};
        uint32_t resolution = 0;
        uint32_t enabled = 0;
        /// @brief カスケードごとの平均二乗傾斜（x・z の傾きの二乗和の平均）
        float cascadeMeanSquareSlope[3] = { 0.0f, 0.0f, 0.0f };
        /// @brief カスケードより細かい波の平均二乗傾斜（FFTOceanSpectrum::GetFineWaveMeanSquareSlope）
        float fineWaveMeanSquareSlope = 0.0f;
        /// @brief 波群エンベロープの位相のずれ [rad]（FFTOceanSpectrum::ComputeWaveGroupPhase）
        float waveGroupPhase[3] = { 0.0f, 0.0f, 0.0f };
    };

    /// @brief 濡れ跡の表の標本数（WetSurface.hlsli の kWetSurfaceSampleCount と同じ）
    static constexpr uint32_t kWaterWetnessSampleCount = 64;

    /// @brief 水が引いたあとの濡れ跡の表（WaterWetnessHistory が作る）
    /// @details 今の水面から上へ等間隔に、その高さの面の濡れ具合 [0,1] を並べる
    struct WaterWetnessBinding {
        uint32_t enabled = 0;         ///< 1 = 濡れ跡を描く
        float bottomHeight = 0.0f;    ///< 表の下端（今の水面の高さ）[m]
        float samplesPerMeter = 0.0f; ///< 1 m あたりの標本の数
        float wetness[kWaterWetnessSampleCount] = {}; ///< 下端から上へ並べた濡れ具合
    };

    /// @brief 水面の形状を再現するのに必要な状態（水面高さ・時刻・波パラメータ）
    /// @note 水面パスと RT パス・水中判定が同じ波面を見るための単一の情報源
    struct WaterSurfaceData {
        float waterHeight = 0.0f;
        float tideHeight = 0.0f; ///< waterHeight のうち、潮でトランスフォームの高さから上下させた分 [m]
        uint32_t activeWaveCount = 0;
        float time = 0.0f;
        uint32_t simulationType = static_cast<uint32_t>(WaterWaveModelType::Gerstner); ///< 描いている波のモデル
        WaveParams waves[kMaxWaterSurfaceWaveCount]{};
        float maxCrestHeight = 0.0f; ///< 描かれる水面が waterHeight から上がる高さの上限 [m]（0 なら分からない）

        // FFT の海の波面のテクスチャ（RT と水面の高さの問い合わせが読む）
        WaterFFTOceanInput fftOcean{};

        // 水面メッシュのワールドXZ範囲（AABB）。コースティクスは解析的な無限水面として
        // 評価されるため、この矩形で受光側をマスクしないと「水面高さより低い場所すべて」
        // （無限市松床など水域の外）にも集光模様が投影されてしまう。
        // regionValid == 0 の場合は範囲制限なし（従来挙動）。
        float regionCenterXZ[2] = { 0.0f, 0.0f };
        float regionHalfExtentXZ[2] = { 0.0f, 0.0f };
        uint32_t regionValid = 0;

        // 水面メッシュの頂点グリッド分割数。RTコースティクスの coverage 判定は
        // 「実際にラスタライザが描く三角形メッシュ」と同一基準で波面を評価する必要があり
        // （波打ち際バグ⑨）、その格子の再現に使う。以前はシェーダー側に 256 が
        // ハードコードされ、シーン側のメッシュ変更で静かに壊れる構造だった。
        float meshSubdivisions = 256.0f;

        // 粗い格子の頂点の変位（WaterShoreMeshDisplacement が頂点ごとに書く。RT と高さの問い合わせは三角形補間で読む）
        uint32_t coarseMeshDisplacementSrvIndex = 0; ///< SRV のヒープの中の番号
        uint32_t coarseMeshVertexCount = 0;          ///< 一辺の頂点の数（0 = テクスチャなし）

        // 岸の細かい格子（WaterSurfaceMeshGenerator）。範囲は海底の高さと同じで、
        // 範囲の中はこの格子の三角形で、範囲の外は粗い格子の三角形で水面を描く
        uint32_t shoreMeshEnabled = 0;
        float shoreMeshOriginXZ[2] = { 0.0f, 0.0f }; ///< 範囲の XZ の最小の角 [m]
        float shoreMeshSize = 0.0f;                  ///< 範囲の一辺の長さ [m]
        float shoreMeshCellSize = 0.0f;              ///< 1 マスの幅 [m]
        float shoreMeshBlendWidth = 0.0f;            ///< 範囲の端から内側へ、粗い格子の形から移す幅 [m]
        float shoreRunupHeight = 0.0f;               ///< 水際が上がる高さの平均 [m]（0 = 遡上なし。WaterShoreRunup.hlsli）
        uint32_t shoreMeshDisplacementSrvIndex = 0;  ///< 岸の格子の頂点の変位（WaterShoreMeshDisplacement）の SRV のヒープの中の番号

        // 岸の格子の外を囲む輪（WaterSurfaceMeshGenerator）。輪 k の 1 マスと一辺の長さは岸の格子の 2^k 倍で、
        // 輪 k の範囲の中で輪 k − 1（輪 0 は岸の格子）の範囲の外を輪 k の三角形で描く
        uint32_t ringCount = 0;                       ///< 描く輪の数（0 = 輪なし。岸の格子を描くときだけ）
        float ringOriginsXZ[4][2] = {};               ///< 輪ごとの範囲の XZ の最小の角 [m]
        uint32_t ringDisplacementSrvIndex = 0;        ///< 輪の頂点の変位（Texture2DArray。スライス k − 1 が輪 k）の SRV のヒープの中の番号

        /// 沖から岸へ寄せる波の、水深 12m での高さの平均 [m]（0 = 寄せる波なし。WaterShoreRunup.hlsli の EvaluateShoreWave）
        float shoreWaveHeight = 0.0f;

        // 海の範囲マップ。水深と上の物までの高さで波の変位を弱める
        WaterSeaMapBinding seaMap{};

        // 水が引いたあとの濡れ跡
        WaterWetnessBinding wetness{};

        // 水の波紋（RT の水面と高さの問い合わせの形と法線へ足す）
        WaterRippleBinding ripple{};
    };

}
