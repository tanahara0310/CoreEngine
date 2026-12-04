#pragma once

#include <d3d12.h>

#include "Graphics/Water/WaterSurfaceData.h"

namespace CoreEngine
{
    class AtmosphereManager;

    /// @brief 水面描画で使用する GPU ディスクリプタ群をまとめた構造体
    /// @details WaterSurfaceComponent から描画リソース保持責務を切り離すための中間構造。
    struct WaterRenderResources {
        D3D12_GPU_DESCRIPTOR_HANDLE reflectionSRV = { 0 };
        D3D12_GPU_DESCRIPTOR_HANDLE sceneDepthSRV = { 0 };
        D3D12_GPU_DESCRIPTOR_HANDLE sceneColorSRV = { 0 };
        D3D12_GPU_DESCRIPTOR_HANDLE refractionColorSRV = { 0 };
        D3D12_GPU_DESCRIPTOR_HANDLE fftDisplacementSRV = { 0 };
        D3D12_GPU_DESCRIPTOR_HANDLE fftNormalSRV = { 0 };
        D3D12_GPU_DESCRIPTOR_HANDLE fftJacobianSRV = { 0 };
        // 蓄積泡（FFTOceanFoamAccumulate.CS 出力の ping-pong 直近書き込み側）
        D3D12_GPU_DESCRIPTOR_HANDLE fftFoamSRV = { 0 };

        // ---- 大気散乱（Aerial Perspective）----
        /// @brief 大気散乱定数の持ち主（定数のアドレスはバインドするときに取る）
        const AtmosphereManager* atmosphere = nullptr;
        D3D12_GPU_DESCRIPTOR_HANDLE cameraVolumeSRV = { 0 };
        D3D12_GPU_DESCRIPTOR_HANDLE skyViewSRV = { 0 };

        // ---- 空アンビエント（Sky Irradiance SH。水中インスキャッタの天空光）----
        D3D12_GPU_DESCRIPTOR_HANDLE skyIrradianceSRV = { 0 };

        // ---- 空スペキュラキューブマップ（空＋雲。平面反射への雲合成用）----
        D3D12_GPU_DESCRIPTOR_HANDLE skyEnvironmentSRV = { 0 };

        // ---- 水面の日向率（RT 反射パスの 2 枚目の出力。0=影 / 1=日向）----
        D3D12_GPU_DESCRIPTOR_HANDLE sunVisibilitySRV = { 0 };

        // ---- 海底の高さ（カメラの周りの範囲。R32_FLOAT のワールド Y）----
        D3D12_GPU_DESCRIPTOR_HANDLE seabedHeightSRV = { 0 };

        // ---- 岸の泡（海底の高さと同じ範囲。(被覆率, 寄せ・引きのずれ x, z, 0)）----
        D3D12_GPU_DESCRIPTOR_HANDLE shoreFoamSRV = { 0 };

        // ---- 岸の格子の頂点の値（WaterShoreMeshDisplacement が書く。(変位 xyz, 物が起こした波紋の高さ) と
        //      (沖から寄せる波の傾き xy, 砕けた波の泡 zw)）----
        D3D12_GPU_DESCRIPTOR_HANDLE shoreMeshDisplacementSRV = { 0 };
        D3D12_GPU_DESCRIPTOR_HANDLE shoreMeshSurfaceSRV = { 0 };

        // ---- 岸の格子の外を囲む輪の頂点の値（WaterShoreMeshDisplacement が書く。スライス k − 1 が輪 k の
        //      (変位 xyz, 物が起こした波紋の高さ) と (沖から寄せる波の傾き xy, 峰の頂の泡 z)）----
        D3D12_GPU_DESCRIPTOR_HANDLE ringMeshDisplacementSRV = { 0 };
        D3D12_GPU_DESCRIPTOR_HANDLE ringMeshSurfaceSRV = { 0 };

        // ---- 海の範囲マップ（水面の範囲全体。(水深, 上の物までの高さ, 粗い格子用の 2 つ)）----
        D3D12_GPU_DESCRIPTOR_HANDLE seaMapSRV = { 0 };

        // ---- 水の波紋（段ごとの (高さ, ∂h/∂x, ∂h/∂z, 0)）----
        D3D12_GPU_DESCRIPTOR_HANDLE rippleSRV = { 0 };

        // ---- 物がかき回した所の泡 (F, B, vx, vz) と流れ (ux, uz) ----
        D3D12_GPU_DESCRIPTOR_HANDLE objectFoamSRV = { 0 };
        D3D12_GPU_DESCRIPTOR_HANDLE objectFoamFlowSRV = { 0 };

        // ---- 泡の模様の画像（網目と気泡の粒。(泡になる順, 明るさ)）----
        D3D12_GPU_DESCRIPTOR_HANDLE foamNetSRV = { 0 };
        D3D12_GPU_DESCRIPTOR_HANDLE foamGrainSRV = { 0 };

        /// @brief 反射テクスチャが接続済みか返す
        bool HasReflectionTexture() const;

        /// @brief 水面の日向率テクスチャが接続済みか返す
        bool HasSunVisibility() const;

        /// @brief 海底の高さテクスチャが接続済みか返す
        bool HasSeabedHeight() const;

        /// @brief 岸の泡テクスチャが接続済みか返す
        bool HasShoreFoam() const;

        /// @brief 岸の格子の頂点の値が接続済みか返す
        bool HasShoreMeshDisplacement() const;
        bool HasRingMeshDisplacement() const;

        /// @brief 海の範囲マップが接続済みか返す
        bool HasSeaMap() const;

        /// @brief 水の波紋の面が接続済みか返す
        bool HasRipple() const;

        /// @brief 物がかき回した所の泡と流れが接続済みか返す
        bool HasObjectFoam() const;

        /// @brief 泡の模様の画像が接続済みか返す
        bool HasFoamPattern() const;

        /// @brief シーン深度テクスチャが接続済みか返す
        bool HasSceneDepth() const;

        /// @brief シーンカラーテクスチャが接続済みか返す
        bool HasSceneColor() const;

        /// @brief 屈折結果テクスチャが接続済みか返す
        bool HasRefractionColor() const;

        /// @brief FFT Ocean 用の主要 SRV が接続済みか返す
        bool HasFFTOceanTextureSRVs() const;

        /// @brief 大気散乱（Aerial Perspective）リソース一式が接続済みか返す
        bool HasAtmosphere() const;
    };

    /// @brief 「毎フレーム Engine 側が決める」水面描画の外部結線一式
    /// @details WaterFrameConstants のうち、UI が保持する値ではなく
    ///          Engine のリソース状態から毎フレーム導出する分だけをここが運ぶ。
    struct WaterFrameBinding {
        /// @brief 描画で参照する SRV / CBV 一式
        WaterRenderResources resources{};

        /// @brief 空アンビエント（Sky Irradiance SH）の輝度スケール
        float skyAmbientScale = 0.3f;

        /// @brief カスケードより細かい波の平均二乗傾斜（FFT を使わないときは 0）
        float fineWaveMeanSquareSlope = 0.0f;

        /// @brief 大気アクティブ＋SH 生成済みか（シェーダー側の参照可否）
        bool skyAmbientEnabled = false;

        /// @brief 水面へ空気遠近感（Aerial Perspective）を適用するか
        bool aerialPerspectiveEnabled = false;

        /// @brief 空スペキュラキューブマップを反射へ合成するか
        bool skyEnvReflectionEnabled = false;

        /// @brief 深度線形化に使う描画カメラの near クリップ
        /// @details エディタの far=100000 デバッグカメラと実行時 far=1000 の
        ///          リリースカメラで値が変わるため、シェーダー定数にしてはいけない
        ///          （水柱厚さが狂い、波打ち際に段差が線として出る）。
        float cameraNearZ = 0.1f;

        /// @brief 深度線形化に使う描画カメラの far クリップ
        float cameraFarZ = 1000.0f;

        /// @brief 海底の高さを測った範囲の XZ の最小の角 [m]
        float seabedOriginXZ[2] = { 0.0f, 0.0f };

        /// @brief 海底の高さを測った範囲の一辺の長さ [m]（0 なら範囲なし）
        float seabedSize = 0.0f;

        /// @brief 海底の高さの範囲を岸の細かい格子で描くか
        bool shoreMeshEnabled = false;

        /// @brief 岸の格子の外を囲む輪の数（0 = 輪なし）と、輪ごとの範囲の XZ の最小の角 [m]
        uint32_t meshRingCount = 0;
        float meshRingOriginsXZ[4][2] = {};

        /// @brief 水際が上がる高さの平均 [m]（0 = 遡上なし）と、その時刻 [s]
        float shoreRunupHeight = 0.0f;
        float shoreRunupTime = 0.0f;

        /// @brief 沖から岸へ寄せる波の、水深 12m での高さの平均 [m]（0 = 寄せる波なし）
        float shoreWaveHeight = 0.0f;

        /// @brief 海の範囲マップの範囲と波を弱める係数（地図が無ければ resolution が 0）
        WaterSeaMapBinding seaMap{};

        /// @brief 水の波紋の格子の範囲（波紋が無ければ enabled が 0）
        WaterRippleBinding ripple{};

        /// @brief 物がかき回した所の泡の格子の範囲（泡が無ければ enabled が 0）
        WaterObjectFoamBinding objectFoam{};
    };
}
