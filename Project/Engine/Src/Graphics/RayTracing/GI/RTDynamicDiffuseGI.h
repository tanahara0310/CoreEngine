#pragma once

#include <d3d12.h>
#include <wrl.h>
#include <cstdint>
#include <memory>

#include "Graphics/RayTracing/Effect/RTEffect.h"
#include "Graphics/RayTracing/RayTracingDispatchInfo.h"
#include "Graphics/RayTracing/RayTracingOutputViewSet.h"
#include "Graphics/Render/GBuffer/GBufferDrawers.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/Shader/ShaderBindingContract.h"
#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector2.h"
#include "Math/Vector/Vector3.h"
#include "Math/Vector/Vector4.h"

namespace CoreEngine
{
    class GraphicsCore;
    class DescriptorAllocator;
    class AccelerationStructureManager;
    class PipelineStateManager;
    class GpuTimestampProfiler;
    struct RenderContext;
    struct RTHitShadingInput;

    /// @brief 点の入れ物（HLSL の DDGIVolume と同じ並び）
    struct DDGIVolumeGpu {
        static constexpr uint32_t kMaxCascades = 3;

        Vector4 cascadeOriginSpacing[kMaxCascades]; // offset   0：xyz = 格子 (0,0,0) の位置 / w = 点の間隔 [m]
        Vector4 cascadeScroll[kMaxCascades];        // offset  48：xyz = 格子の巡回のずれ（整数）
        uint32_t probeCountX;                       // offset  96
        uint32_t probeCountY;                       // offset 100
        uint32_t probeCountZ;                       // offset 104
        uint32_t cascadeCount;                      // offset 108
        Vector2 irradianceTexelSize;                // offset 112：1 / 照り返しの画像の大きさ
        Vector2 distanceTexelSize;                  // offset 120：1 / 距離の画像の大きさ
        float normalBias;                           // offset 128
        float viewBias;                             // offset 132
        float intensity;                            // offset 136
        uint32_t raysPerProbe;                      // offset 140
    };
    static_assert(sizeof(DDGIVolumeGpu) == 144, "DDGIVolumeGpu と HLSL の DDGIVolume の大きさが違う");

    /// @brief 動く光の照り返し（DDGI）の調整値（実体は CVar "r.DDGI.*"）
    struct DDGISettings {
        bool enabled = false;                ///< 点を測る（入れたときに画像を作る）
        Vector3 volumeCenter{ 0.0f, 4.0f, 0.0f }; ///< 入れ物の中心 [m]
        float probeSpacing = 1.5f;           ///< 点の間隔 [m]
        int raysPerProbe = 128;              ///< 1 点のレイの本数
        int probesPerFrame = 4096;           ///< 1 フレームに測る点の数の上限
        float hysteresis = 0.97f;            ///< 前の値を残す割合
        float maxRayDistance = 200.0f;       ///< レイの長さ [m]
        float normalBias = 0.1f;             ///< 読む位置を法線へずらす量（点の間隔に対する割合）
        float viewBias = 0.2f;               ///< 読む位置を視点へずらす量（点の間隔に対する割合）
        float intensity = 1.0f;              ///< 照り返しの強さ
        float backfaceRatio = 0.25f;         ///< 裏に当たったレイがこの割合を超えた点は照り返しを測り直さない
        bool debugProbes = false;            ///< 点を球で描く
        float debugProbeRadius = 0.12f;      ///< 球の半径（点の間隔に対する割合）
    };

    /// @brief 動く光の照り返し（DDGI）
    /// @details 格子に並べた点から全方向へレイを撃ち、当たった面の明るさと距離を
    ///          点ごとの小さな画像（八面体に畳んだ照り返しと距離）へ少しずつ混ぜる。
    ///          当たった面の環境光には前のフレームの点の値を使い、跳ね返りを重ねる。
    ///          毎フレーム Update を 1 回呼ぶ（ビューが複数あっても 1 回）。
    class RTDynamicDiffuseGI : public RTEffect, private IGBufferDrawer {
    public:
        /// @brief 1 段の点の数（横・高さ・奥行き）
        static constexpr uint32_t kProbeCountX = 24;
        static constexpr uint32_t kProbeCountY = 12;
        static constexpr uint32_t kProbeCountZ = 24;
        /// @brief 1 点の照り返しの画素の数（縁を含む一辺）
        static constexpr uint32_t kIrradianceTexels = 8;
        /// @brief 1 点の距離の画素の数（縁を含む一辺）
        static constexpr uint32_t kDistanceTexels = 16;
        /// @brief 1 点のレイの本数の上限（DDGICommon.hlsli の kDDGIMaxRaysPerProbe と同じ）
        static constexpr uint32_t kMaxRaysPerProbe = 256;
        /// @brief 距離の画像の 1 画素に効くレイの表の長さ（DDGICommon.hlsli の kDDGIDistanceWeightEntries と同じ）
        static constexpr uint32_t kDistanceWeightEntries = 48;

        RTDynamicDiffuseGI();
        ~RTDynamicDiffuseGI() override;

        bool Initialize(const RTEffectInitContext& init) override;
        void BeginFrame() override;

        /// @brief パイプラインが使える状態か
        bool IsInitialized() const { return initialized_; }

        /// @brief CVar r.DDGI.Enabled の値
        static bool IsEnabledByCVar();

        /// @brief このフレームの点を測って混ぜる（同じフレームに 2 回呼んでも 1 回だけ撃つ）
        /// @param frameNumber フレームの通し番号
        /// @param hitShading  当たった面を照らす入力（enabled = false なら撃たない）
        /// @param profiler    段ごとの GPU 時間を測る先（nullptr なら測らない）
        void Update(ID3D12GraphicsCommandList* cmdList, uint64_t frameNumber,
            const RTHitShadingInput& hitShading, GpuTimestampProfiler* profiler);

        /// @brief 点の画像がそろっていて、1 回以上測ったか
        bool HasProbes() const { return texturesReady_ && hasUpdated_; }

        /// @brief 点の入れ物の定数（読む側のシェーダへ渡す）
        const DDGIVolumeGpu& GetVolume() const { return volume_; }

        /// @brief 照り返し・距離・点の状態の SRV（HasProbes() のときだけ有効）
        D3D12_GPU_DESCRIPTOR_HANDLE GetIrradianceSRV() const { return textures_.GetSRVHandle(kSlotIrradiance); }
        D3D12_GPU_DESCRIPTOR_HANDLE GetDistanceSRV() const { return textures_.GetSRVHandle(kSlotDistance); }
        D3D12_GPU_DESCRIPTOR_HANDLE GetProbeDataSRV() const { return textures_.GetSRVHandle(kSlotProbeData); }

        /// @brief 直近の更新の診断情報
        const RayTracingDispatchInfo& GetDispatchInfo() const { return dispatchInfo_; }

        /// @brief 今の調整値（Update の頭で CVar から取り込む）
        const DDGISettings& GetSettings() const { return settings_; }

    private:
        /// @brief 画像のスロット
        enum Slot : uint32_t {
            kSlotIrradiance, kSlotDistance, kSlotProbeData, kSlotRayData, kSlotDistanceWeights, kSlotCount
        };

        /// @brief 1 本のコンピュートシェーダのパイプライン
        struct ComputePipeline {
            RootSignatureManager rootSignature;
            Microsoft::WRL::ComPtr<ID3D12PipelineState> pipelineState;
            BindingTable bindings;
        };

        /// @brief CVar（"r.DDGI.*"）の値を settings_ へ取り込む
        void SyncSettingsFromCVars();

        /// @brief settings_ から点の入れ物の定数を作る
        void BuildVolume();

        /// @brief 画像を作る（大きさが同じなら何もしない）
        bool EnsureTextures();

        /// @brief コンピュートシェーダのパイプラインを作る
        bool CreateComputePipeline(const RTEffectInitContext& init, const wchar_t* file, const char* name,
            const ShaderBindingDecl* decls, size_t declCount, bool hitShading, ComputePipeline& out);

        /// @brief 点の球を描くパイプラインを作る
        bool CreateProbeDebugPipeline(const RTEffectInitContext& init);

        /// @brief 点の状態を「まだ測っていない」に戻す
        void ResetProbes(ID3D12GraphicsCommandList* cmdList);

        /// @brief 点を球で G バッファへ描く
        void DrawGBuffer(const RenderContext& context) override;

        GraphicsCore* dxCommon_ = nullptr;
        DescriptorAllocator* descriptorAllocator_ = nullptr;
        AccelerationStructureManager* asMgr_ = nullptr;

        ComputePipeline tracePipeline_;
        ComputePipeline distanceWeightsPipeline_;
        ComputePipeline blendIrradiancePipeline_;
        ComputePipeline blendDistancePipeline_;
        ComputePipeline resetPipeline_;

        RootSignatureManager probeDebugRootSignature_;
        std::unique_ptr<PipelineStateManager> probeDebugPipelines_;
        ID3D12PipelineState* probeDebugPipelineState_ = nullptr;
        BindingTable probeDebugBindings_;
        bool probeDebugRegistered_ = false;
        Matrix4x4 probeDebugPrevViewProjection_{};
        uint64_t probeDebugPrevFrame_ = UINT64_MAX;

        RayTracingOutputViewSet textures_;
        bool texturesReady_ = false;
        bool needsReset_ = true;
        bool hasUpdated_ = false;
        bool initialized_ = false;

        DDGISettings settings_;
        DDGIVolumeGpu volume_{};
        Vector3 appliedCenter_{};
        float appliedSpacing_ = 0.0f;
        uint32_t nextProbe_ = 0;          ///< 次のフレームに測る最初の点の通し番号
        uint64_t lastUpdateFrame_ = UINT64_MAX;
        uint32_t rotationSeed_ = 0;       ///< レイの向きを回す乱数の列の番号
        RayTracingDispatchInfo dispatchInfo_{};
    };
}
