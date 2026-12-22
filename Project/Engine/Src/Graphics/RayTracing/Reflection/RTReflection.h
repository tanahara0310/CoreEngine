#pragma once

#include <d3d12.h>
#include <wrl.h>
#include <cstdint>

#include "Graphics/RHI/Resource/GpuResource.h"
#include "Graphics/RayTracing/Effect/RTEffect.h"
#include "Graphics/RayTracing/RTHitShading.h"
#include "Graphics/RayTracing/RayTracingDispatchInfo.h"
#include "Graphics/RayTracing/RayTracingOutputViewSet.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/Shader/ShaderBindingContract.h"
#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector3.h"
#include "Math/Vector/Vector4.h"

namespace CoreEngine
{
    class GraphicsCore;
    class DescriptorAllocator;
    class AccelerationStructureManager;
    class ShaderProgramCache;

    /// @brief 物の映り込みの調整値（実体は CVar "r.RTReflection.*"）
    struct RTReflectionSettings {
        float intensity = 1.0f;      ///< レイの結果を使う割合（0 = 空の映り込みだけ）
        float maxRoughness = 0.5f;   ///< これ以上の粗さの面では撃たない
        float roughnessFade = 0.1f;  ///< 粗さの上限の手前で、空の映り込みへ移す幅
        float maxDistance = 500.0f;  ///< レイの長さ [m]
    };

    /// @brief 物の映り込みのレイを撃つための入力
    struct RTReflectionInput {
        D3D12_GPU_DESCRIPTOR_HANDLE sceneDepthSRV{};
        D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSRV{};
        Matrix4x4 invViewProjection{};             ///< 深度からワールド座標を戻す行列
        Vector3 viewPosition{};                    ///< カメラの位置
        uint32_t width = 0;                        ///< 画面の幅
        uint32_t height = 0;                       ///< 画面の高さ
        Vector4 backgroundColor{};                 ///< 空が無いときに、当たらなかったレイが返す色（リニア）
        bool waterEnabled = false;                 ///< true なら水面より下の画素では撃たない
        float waterHeight = 0.0f;                  ///< 水面の高さ [m]
        float waterRegionCenterXZ[2] = {};         ///< 水面の範囲の中心
        float waterRegionHalfExtentXZ[2] = {};     ///< 水面の範囲の半分の幅
        RTHitShadingInput hitShading{};            ///< 当たった面を照らす値
    };

    /// @brief 物の映り込み（レイトレーシング反射）
    /// @details つやのある面の画素から鏡の向きへレイを撃ち、当たった面の明るさを画像に書く
    ///          （画面の解像度・rgb = 面に入ってくる光の明るさ / a = 空の映り込みを置き換える割合）。
    ///          遅延ライティングが空の映り込みと混ぜる。
    class RTReflection : public RTEffect {
    public:
        bool Initialize(const RTEffectInitContext& init) override;
        void BeginFrame() override;
        void OnResize(uint32_t width, uint32_t height) override;

        /// @brief パイプラインが使える状態か
        bool IsInitialized() const { return initialized_; }

        /// @brief CVar r.RTReflection.Enabled の値
        static bool IsEnabledByCVar();

        /// @brief レイを撃って画像を書く
        /// @return 書いたら true
        bool Trace(ID3D12GraphicsCommandList* cmdList, const RTReflectionInput& input);

        /// @brief 今フレームにレイを撃ったか
        bool IsDispatchedThisFrame() const { return dispatchedThisFrame_; }

        /// @brief 出力の SRV と実体
        D3D12_GPU_DESCRIPTOR_HANDLE GetOutputSRV() const { return textures_.GetSRVHandle(kSlotOutput); }
        GpuResource& GetOutput() { return textures_.Resource(kSlotOutput); }

        /// @brief 直近のディスパッチの診断情報
        const RayTracingDispatchInfo& GetDispatchInfo() const { return dispatchInfo_; }

        /// @brief 今の調整値（Trace の頭で CVar から取り込む）
        const RTReflectionSettings& GetSettings() const { return settings_; }

    private:
        /// @brief 画像のスロット
        enum TextureSlot : uint32_t { kSlotOutput = 0 };

        /// @brief CVar（"r.RTReflection.*"）の値を settings_ へ取り込む
        void SyncSettingsFromCVars();

#ifdef CORE_EDITOR
        /// @brief 画素デバッガの記録版のパイプライン（初めて記録するフレームに作る。作れなければ nullptr）
        ID3D12PipelineState* GetRayRecordPipeline();

        ShaderProgramCache* shaderProgramCache_ = nullptr;
        Microsoft::WRL::ComPtr<ID3D12PipelineState> recordPipelineState_;
        bool recordPipelineFailed_ = false;
#endif

        GraphicsCore* dxCommon_ = nullptr;
        DescriptorAllocator* descriptorAllocator_ = nullptr;
        AccelerationStructureManager* asMgr_ = nullptr;

        RootSignatureManager rootSigMgr_;
        Microsoft::WRL::ComPtr<ID3D12PipelineState> pipelineState_;
        BindingTable bindings_;
        bool initialized_ = false;

        RayTracingOutputViewSet textures_;
        RTReflectionSettings settings_;
        RayTracingDispatchInfo dispatchInfo_{};
        bool dispatchedThisFrame_ = false;
    };
}
