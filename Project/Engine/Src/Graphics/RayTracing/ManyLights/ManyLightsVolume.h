#pragma once

#include <d3d12.h>
#include <cstdint>

#include "Graphics/Light/LightData.h"
#include "Graphics/Pipeline/ComputePass.h"
#include "Graphics/RayTracing/Effect/RTEffect.h"
#include "Graphics/RayTracing/RayTracingDispatchInfo.h"
#include "Graphics/RayTracing/RayTracingHitData.h"
#include "Graphics/RayTracing/RayTracingOutputViewSet.h"

namespace CoreEngine
{
    struct ViewInfo;

    /// @brief 影の格子を作るのに使う物
    struct ManyLightsVolumeInput {
        const ViewInfo* view = nullptr;
        D3D12_GPU_DESCRIPTOR_HANDLE sceneDepthSRV{};
        D3D12_GPU_DESCRIPTOR_HANDLE localLightsSRV{};    ///< 点光源・スポット・エリアの表
        D3D12_GPU_DESCRIPTOR_HANDLE lightGridListSRV{};  ///< 画面用の格子のライトの列
        D3D12_GPU_DESCRIPTOR_HANDLE lightGridCellsSRV{}; ///< 画面用の格子の升
        D3D12_GPU_DESCRIPTOR_HANDLE lightProfilesSRV{};  ///< 配光の表
        LightCounts lightCounts{};                       ///< 画面用の格子の引き方
        RTHitTableIndices hitTables{};                   ///< 材質の表（そろわなければアルファを調べない）
        float distance = 0.0f;                           ///< 影の格子が少なくとも届く奥行き [m]
        uint32_t width = 0;
        uint32_t height = 0;
    };

    /// @brief 霧・半透明の物・水面・粒が読む、点光源・スポット・エリアの影の格子
    /// @details 画面にそろえた粗い 3D の画像。升ごとに、届くライトをくじで選んで影のレイを撃ち、
    ///          「影のある光」と「影の無い光」を前のフレームの分と混ぜて持つ。
    ///          読む側は、影の無い式で求めた明るさに 2 つの比を掛ける（Include/Lighting/LightShadowVolume.hlsli）。
    class ManyLightsVolume : public RTEffect {
    public:
        bool Initialize(const RTEffectInitContext& init) override;
        void BeginFrame() override;
        void OnResize(uint32_t width, uint32_t height) override;

        bool IsInitialized() const { return initialized_; }

        /// @brief CVar r.ManyLights.VolumeShadow の値
        static bool IsEnabledByCVar();

        /// @brief 影の格子を作る
        /// @return 作れたら true（GetSRV と GetLightCounts を後のパスへ渡す）
        bool Build(ID3D12GraphicsCommandList* cmdList, const ManyLightsVolumeInput& input);

        /// @brief 今フレームに作った画像
        D3D12_GPU_DESCRIPTOR_HANDLE GetSRV() const { return textures_.GetSRVHandle(current_); }

        /// @brief 影の格子の引き方を書き足した、ライトの数の定数
        const LightCounts& GetLightCounts() const { return lightCounts_; }

        /// @brief 直近のディスパッチの診断情報
        const RayTracingDispatchInfo& GetDispatchInfo() const { return dispatchInfo_; }

    private:
        static constexpr uint32_t kVolumeCount = 2; ///< 今と前のフレームの分

        void ReleaseVolumes();

        GraphicsCore* dxCommon_ = nullptr;
        DescriptorAllocator* descriptorAllocator_ = nullptr;
        AccelerationStructureManager* asMgr_ = nullptr;

        ComputePass pass_;
        bool initialized_ = false;

        RayTracingOutputViewSet textures_;
        uint32_t current_ = 0;               ///< 今フレームに書く画像の番号
        LightCounts lightCounts_{};          ///< 直近に作った影の格子の引き方
        Matrix4x4 previousViewProjection_{}; ///< 直近に作ったときの View * Projection（ジッタ無し）
        uint64_t lastFrame_ = 0;             ///< 直近に作ったフレームの番号（0 = 混ぜられる物が無い）
        uint32_t frameCount_ = 0;
        RayTracingDispatchInfo dispatchInfo_{};
    };
}
