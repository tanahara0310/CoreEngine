#pragma once

#include <d3d12.h>
#include <span>
#include <vector>

#include "LightData.h"
#include "Graphics/RHI/Resource/GpuStructuredBuffer.h"
#include "Graphics/RHI/Resource/PerFrameConstants.h"
#include "Graphics/RHI/Resource/PerFrameStructuredBuffer.h"

namespace CoreEngine
{
    class GraphicsCore;

    /// @brief ライトの値を GPU に置く場所
    /// @details 平行光源の配列と定数は毎フレーム写す。点光源・スポット・エリアは 1 本の表に置き、
    ///          値の変わった行だけを写す。表の行の番号は、ライトが生きている間は変わらない。
    class LightBufferManager
    {
    public:
        /// @param maxDirectionalLights 平行光源の最大数
        /// @param localLightRows 点光源・スポット・エリアの表の行の数
        void Initialize(GraphicsCore& graphics, uint32_t maxDirectionalLights, uint32_t localLightRows);

        /// @brief 平行光源の値を差し替える
        void SetDirectionalLights(std::span<const DirectionalLightData> lights);

        /// @brief 表の 1 行の値を差し替える（同じ値なら何もしない）
        void SetLocalLight(uint32_t row, const LocalLightData& light);

        /// @brief 画面用の格子の引き方を差し替える（平行光源の数は変えない）
        void SetGridConstants(LightCounts constants);

        /// @brief 表の、値の変わった行を GPU へ写す（シェーダが読む前に、フレームに 1 回呼ぶ）
        void UploadLocalLights(ID3D12GraphicsCommandList* cmdList);

        /// @brief 点光源・スポット・エリアの表（CPU 側の今の値）
        std::span<const LocalLightData> GetLocalLights() const { return localLights_; }

        /// @brief ライトの数と格子の引き方の定数（そのフレームの記録中だけ有効）
        D3D12_GPU_VIRTUAL_ADDRESS GetLightCountsGPUAddress() const { return lightCounts_.Address(); }

        /// @brief 平行光源の配列（そのフレームの記録中だけ今の値を保つ）
        D3D12_GPU_DESCRIPTOR_HANDLE GetDirectionalLightsSRVHandle() const { return directionalLights_.Srv(); }

        /// @brief 点光源・スポット・エリアの表
        D3D12_GPU_DESCRIPTOR_HANDLE GetLocalLightsSRVHandle() const;

    private:
        GraphicsCore* graphics_ = nullptr;
        PerFrameStructuredBuffer<DirectionalLightData> directionalLights_;
        PerFrameConstants<LightCounts> lightCounts_;
        std::vector<LocalLightData> localLights_;
        GpuStructuredBuffer localLightBuffer_;
        uint32_t dirtyFirst_ = 0; ///< まだ写していない行の始まり
        uint32_t dirtyLast_ = 0;  ///< まだ写していない行の終わりの次（始まりと同じなら無い）
    };
}
