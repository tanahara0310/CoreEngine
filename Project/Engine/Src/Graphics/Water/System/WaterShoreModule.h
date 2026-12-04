#pragma once

#include <d3d12.h>
#include <cstdint>

namespace CoreEngine
{
    class WaterSurfaceComponent;
    struct WaterFrameBinding;
    struct WaterFrameContext;
    struct WaterSurfaceData;
    struct WaterWaveCapabilities;

    /// @brief カメラの周りの海底の高さの範囲と、その範囲を描く岸の細かい格子と、その外を囲む輪を受け持つ
    class WaterShoreModule {
    public:
        /// @brief ゲームのカメラの真下を中心に、海底の高さを測る範囲を決める（同じフレームの RTWaterSeabedPass が測る）
        /// @param waves 水面が描いている波のモデルの機能（岸の細かい格子を使えるか）
        void UpdateWindow(const WaterFrameContext& frame, const WaterWaveCapabilities& waves);

        /// @brief 岸の細かい格子と輪の範囲を snapshot へ書く
        void Capture(const WaterSurfaceComponent& waterPlane, WaterSurfaceData& snapshot) const;

        /// @brief 海底の高さと岸の泡を結線へ書く
        void Bind(WaterFrameBinding& binding) const;

    private:
        /// @brief このフレームの海底の高さの範囲
        struct Window {
            bool valid = false;
            float originXZ[2] = { 0.0f, 0.0f }; ///< 範囲の XZ の最小の角 [m]
            float size = 0.0f;                  ///< 範囲の一辺の長さ [m]
            bool shoreMeshEnabled = false;      ///< 範囲を岸の細かい格子で描くか
            bool shoreMeshDisplacementReady = false;     ///< 岸の格子の頂点の変位を書けるか
            uint32_t shoreMeshDisplacementSrvIndex = 0;  ///< 岸の格子の頂点の変位の SRV のヒープの中の番号
            D3D12_GPU_DESCRIPTOR_HANDLE seabedSRV{};
            D3D12_GPU_DESCRIPTOR_HANDLE shoreFoamSRV{};
            D3D12_GPU_DESCRIPTOR_HANDLE shoreMeshDisplacementSRV{}; ///< 岸の格子の頂点の変位（頂点シェーダーが読む）
            D3D12_GPU_DESCRIPTOR_HANDLE shoreMeshSurfaceSRV{};      ///< 岸の格子の頂点の寄せる波の傾きと泡（頂点シェーダーが読む）
            uint32_t ringCount = 0;                     ///< 岸の格子の外を囲む輪の数
            float ringOriginsXZ[4][2] = {};             ///< 輪ごとの範囲の XZ の最小の角 [m]
            uint32_t ringDisplacementSrvIndex = 0;      ///< 輪の頂点の変位の SRV のヒープの中の番号
            D3D12_GPU_DESCRIPTOR_HANDLE ringDisplacementSRV{}; ///< 輪の頂点の変位（頂点シェーダーが読む）
            D3D12_GPU_DESCRIPTOR_HANDLE ringSurfaceSRV{};      ///< 輪の頂点の寄せる波の傾きと泡（頂点シェーダーが読む）
        };

        Window window_{};
    };
}
