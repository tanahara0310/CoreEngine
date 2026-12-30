#pragma once

#include <d3d12.h>
#include <wrl.h>
#include <array>
#include <cstddef>
#include <cstdint>

#include "Graphics/Light/LightData.h"
#include "Graphics/Pipeline/ComputePass.h"
#include "Graphics/RHI/Resource/GpuStructuredBuffer.h"
#include "Graphics/RayTracing/Effect/RTEffect.h"
#include "Graphics/RayTracing/RayTracingDispatchInfo.h"
#include "Graphics/RayTracing/RayTracingHitData.h"
#include "Graphics/RayTracing/RayTracingOutputViewSet.h"
#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector3.h"

namespace CoreEngine
{
    class GraphicsCore;
    class DescriptorAllocator;
    class AccelerationStructureManager;
    class ShaderProgramCache;

    /// @brief お手本の表示（CVar "r.ManyLights.Reference"）
    enum class ManyLightsReference : int {
        Off = 0,     ///< ふつうに照らす
        AllLights,   ///< 届く全部のライトへ影のレイを撃ち、止まっている間重ねる
        Accumulated, ///< くじで選んだ結果を、止まっている間重ねる
    };

    /// @brief 大量のライトの照明の調整値（実体は CVar "r.ManyLights.*"）
    struct ManyLightsSettings {
        bool halfResolution = true;    ///< 縦横半分の画素でくじを引く
        int raysPerPixel = 1;          ///< 画面の 1 画素あたりの影のレイの本数
        float maxDistance = 500.0f;    ///< 影のレイの長さの上限 [m]
        float shadowBias = 0.01f;      ///< レイの始点を面から離す距離の下限 [m]
        ManyLightsReference reference = ManyLightsReference::Off;
    };

    /// @brief 大量のライトの照明の入力
    struct ManyLightsInput {
        D3D12_GPU_DESCRIPTOR_HANDLE sceneDepthSRV{};
        D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSRV{};
        D3D12_GPU_DESCRIPTOR_HANDLE albedoAOSRV{};
        D3D12_GPU_DESCRIPTOR_HANDLE emissiveMetallicSRV{};
        D3D12_GPU_DESCRIPTOR_HANDLE motionVectorSRV{};
        D3D12_GPU_DESCRIPTOR_HANDLE localLightsSRV{};      ///< 点光源・スポット・エリアの表
        D3D12_GPU_DESCRIPTOR_HANDLE lightGridListSRV{};    ///< 画面用の格子に入っているライトの、表の行の番号
        D3D12_GPU_DESCRIPTOR_HANDLE lightGridCellsSRV{};   ///< 画面用の格子の升ごとの、届くライトの印
        LightCounts lightCounts{};                         ///< 画面用の格子の引き方
        D3D12_GPU_VIRTUAL_ADDRESS wetSurfaceConstants = 0; ///< DeferredLightingTechnique::WetSurfaceConstants
        D3D12_GPU_DESCRIPTOR_HANDLE swashWetnessSRV{};     ///< 浜を上がった膜の濡れ跡（0 = 読まない）
        RTHitTableIndices hitTables{};                     ///< 材質の表（そろわなければアルファを調べない）
        Matrix4x4 invViewProjection{};                     ///< 深度からワールド座標を戻す行列
        Matrix4x4 viewMatrix{};
        Matrix4x4 projection{};
        Vector3 viewPosition{};
        uint32_t width = 0;
        uint32_t height = 0;
    };

    /// @brief 大量のライトの照明（点光源・スポット・エリアを、数に関わらず 1 画素に決まった本数の影のレイで照らす）
    /// @details 縦横半分の画素ごとに、この面を明るくするライトほど当たりやすいくじで選び（Select）、
    ///          選んだライトへ影のレイを撃ち（Trace）、光が届いたライトだけで画面の画素を照らす（Shade）。
    ///          出力は画面の解像度の 2 枚で、拡散（面の色を掛ける前）と、つや（反射の強さを掛ける前）。
    class ManyLights : public RTEffect {
    public:
        bool Initialize(const RTEffectInitContext& init) override;
        void BeginFrame() override;
        void OnResize(uint32_t width, uint32_t height) override;

        /// @brief パイプラインが使える状態か
        bool IsInitialized() const { return initialized_; }

        /// @brief CVar r.ManyLights.Enabled の値
        static bool IsEnabledByCVar();

        /// @brief ライトの届く升を仕分けて、くじの画素ごとに照らすライトを選ぶ
        /// @return このフレームに照らすなら true（後の 2 段を続けて呼ぶ）
        bool Select(ID3D12GraphicsCommandList* cmdList, const ManyLightsInput& input);

        /// @brief 選んだライトへ影のレイを撃つ
        void Trace(ID3D12GraphicsCommandList* cmdList);

        /// @brief 光が届いたライトだけで画面の画素を照らす
        void Shade(ID3D12GraphicsCommandList* cmdList);

        /// @brief 今フレームに照らすか（Select が成功したか）
        bool IsDispatchedThisFrame() const { return dispatchedThisFrame_; }

        /// @brief 拡散の絵の SRV と実体
        D3D12_GPU_DESCRIPTOR_HANDLE GetDiffuseSRV() const { return textures_.GetSRVHandle(kSlotDiffuse); }
        GpuResource& GetDiffuse() { return textures_.Resource(kSlotDiffuse); }

        /// @brief つやの絵の SRV と実体
        D3D12_GPU_DESCRIPTOR_HANDLE GetSpecularSRV() const { return textures_.GetSRVHandle(kSlotSpecular); }
        GpuResource& GetSpecular() { return textures_.Resource(kSlotSpecular); }

        /// @brief 直近のディスパッチの診断情報
        const RayTracingDispatchInfo& GetDispatchInfo() const { return dispatchInfo_; }

        /// @brief 今の調整値（Select の頭で CVar から取り込む）
        const ManyLightsSettings& GetSettings() const { return settings_; }

    private:
        enum TextureSlot : uint32_t {
            kSlotDiffuse = 0, kSlotSpecular,
            kSlotDiffuseMean, kSlotSpecularMean, ///< お手本の表示で重ねた平均
            kSlotCount
        };

        enum WorkBufferSlot : uint32_t {
            kBufferTiles = 0, ///< ライトの届く升の一覧（[0] = 数）
            kBufferSamples,   ///< くじの画素ごとの、選んだライト
            kBufferRays,      ///< 影のレイの一覧（[0] = 数）
            kBufferCounts,    ///< 数えている途中の値
            kBufferArguments, ///< 間接ディスパッチの引数
            kWorkBufferCount
        };

        /// @brief 計算シェーダの種類
        enum PassSlot : uint32_t {
            kPassClassify = 0, kPassArguments, kPassSelect, kPassTrace, kPassShade, kPassReference, kPassAccumulate,
            kPassCount
        };

        /// @brief 数えた値から引数を書く先と計算の仕方
        struct ArgumentsRequest {
            WorkBufferSlot list;    ///< 先頭に数を書く一覧
            uint32_t counterIndex;
            uint32_t itemsPerGroup;
            uint32_t groupsPerItem;
            uint32_t argumentOffset;
            bool resetsCounters;
        };

        bool EnsureTextures(uint32_t width, uint32_t height, bool reference);
        void ReleaseTextures(uint32_t width, uint32_t height);
        bool EnsureWorkBuffers(uint32_t sampleWidth, uint32_t sampleHeight, uint32_t sampleCount);
        void ReleaseWorkBuffers();

        /// @brief CVar の値を settings_ へ取り込む
        void SyncSettingsFromCVars();

        /// @brief お手本の表示で、前のフレームまでの平均に重ねてよい数を返す（カメラか設定が変わったら 0）
        uint32_t UpdateAccumulation(const ManyLightsInput& input);

        /// @brief パイプラインを設定し、面を読むシェーダが共通で使う入力を差す
        void BindSurfacePass(ID3D12GraphicsCommandList* cmdList, PassSlot pass);

        void Classify(ID3D12GraphicsCommandList* cmdList);
        void WriteArguments(ID3D12GraphicsCommandList* cmdList, const ArgumentsRequest& request);
        void DispatchIndirect(ID3D12GraphicsCommandList* cmdList, uint32_t argumentOffset);
        void ShadeReference(ID3D12GraphicsCommandList* cmdList);
        void Accumulate(ID3D12GraphicsCommandList* cmdList);

        GraphicsCore* dxCommon_ = nullptr;
        DescriptorAllocator* descriptorAllocator_ = nullptr;
        AccelerationStructureManager* asMgr_ = nullptr;

        std::array<ComputePass, kPassCount> passes_;
        Microsoft::WRL::ComPtr<ID3D12CommandSignature> dispatchSignature_;
        bool initialized_ = false;

        RayTracingOutputViewSet textures_;
        std::array<GpuStructuredBuffer, kWorkBufferCount> workBuffers_; ///< どれも uint の並び
        uint32_t workSampleWidth_ = 0;
        uint32_t workSampleHeight_ = 0;
        uint32_t workSampleCount_ = 0;
        Microsoft::WRL::ComPtr<ID3D12Resource> rayCountReadback_; ///< 撃った本数の読み戻し（デバッグ窓の表示用）
        const uint32_t* rayCountData_ = nullptr;

        ManyLightsSettings settings_;
        RayTracingDispatchInfo dispatchInfo_{};
        bool dispatchedThisFrame_ = false;
        uint32_t frameCount_ = 0; ///< 乱数の列を進める番号

        // 今フレームの値（Select が決めて、後の段が使う）
        ManyLightsInput input_{};
        uint32_t sampleScale_ = 1;
        D3D12_GPU_VIRTUAL_ADDRESS constantsAddress_ = 0;
        D3D12_GPU_VIRTUAL_ADDRESS lightCountsAddress_ = 0;

        // お手本の表示
        uint32_t accumulatedFrames_ = 0;
        ManyLightsReference accumulatedReference_ = ManyLightsReference::Off;
        Matrix4x4 accumulatedView_{};
        float accumulatedZoom_[2] = {};
    };
}
