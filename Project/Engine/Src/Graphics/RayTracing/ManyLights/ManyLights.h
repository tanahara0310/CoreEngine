#pragma once

#include <d3d12.h>
#include <wrl.h>
#include <array>
#include <cstddef>
#include <cstdint>

#include "Camera/View/ViewRays.h"
#include "Graphics/Light/LightData.h"
#include "Graphics/Pipeline/ComputePass.h"
#include "Graphics/RHI/Resource/GpuStructuredBuffer.h"
#include "Graphics/RayTracing/Effect/RTEffect.h"
#include "Graphics/RayTracing/RayTracingDispatchInfo.h"
#include "Graphics/RayTracing/RayTracingHitData.h"
#include "Graphics/RayTracing/RayTracingOutputViewSet.h"
#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector2.h"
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
        AllLightPoints, ///< 届く全部のライトの、光る面の上の点を 1 つずつ選んで照らし、止まっている間重ねる
    };

    /// @brief くじを引かず、届く全部のライトで照らすお手本か
    constexpr bool UsesAllLights(ManyLightsReference reference)
    {
        return reference == ManyLightsReference::AllLights || reference == ManyLightsReference::AllLightPoints;
    }

    /// @brief 大量のライトの照明の調整値（実体は CVar "r.ManyLights.*"）
    struct ManyLightsSettings {
        bool halfResolution = true;    ///< 縦横半分の画素でくじを引く
        int raysPerPixel = 1;          ///< 画面の 1 画素あたりの影のレイの本数
        float maxDistance = 500.0f;    ///< 影のレイの長さの上限 [m]
        float shadowBias = 0.01f;      ///< レイの始点を面から離す距離の下限 [m]
        bool guideByHistory = true;    ///< 前のフレームで光が届いたライトを、くじで当たりやすくする
        bool denoise = true;           ///< 前のフレームと重ね、まわりの画素とならす
        int maxHistoryFrames = 12;     ///< 前のフレームと重ねる数の上限
        float spatialRadius = 8.0f;    ///< まわりの画素とならす半径の上限 [画素]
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
        D3D12_GPU_DESCRIPTOR_HANDLE lightProfilesSRV{};    ///< 配光の表
        LightCounts lightCounts{};                         ///< 画面用の格子の引き方
        D3D12_GPU_VIRTUAL_ADDRESS wetSurfaceConstants = 0; ///< DeferredLightingTechnique::WetSurfaceConstants
        D3D12_GPU_DESCRIPTOR_HANDLE swashWetnessSRV{};     ///< 浜を上がった膜の濡れ跡（0 = 読まない）
        RTHitTableIndices hitTables{};                     ///< 材質の表（そろわなければアルファを調べない）
        Matrix4x4 invViewProjection{};                     ///< 深度からワールド座標を戻す行列
        Matrix4x4 viewMatrix{};
        Matrix4x4 projection{};
        Vector3 viewPosition{};
        Vector2 jitterNdc{};
        float exposureScale = 1.0f;                        ///< 今フレームの露出の倍率
        uint32_t width = 0;
        uint32_t height = 0;
    };

    /// @brief 大量のライトの照明（点光源・スポット・エリアを、数に関わらず 1 画素に決まった本数の影のレイで照らす）
    /// @details 縦横半分の画素ごとに、この面を明るくするライトほど当たりやすいくじで選び（Select）、
    ///          選んだライトへ影のレイを撃ち（Trace）、光が届いたライトだけで画面の画素を照らし（Shade）、
    ///          前のフレームとまわりの画素でざらつきを消す（Denoise）。光が届いたライトは升ごとに覚えて、
    ///          次のフレームのくじで当たりやすくする。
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

        /// @brief 影のレイの長さの上限 [m]（CVar r.ManyLights.MaxDistance の値）
        static float GetMaxRayDistance();

        /// @brief ライトの届く升を仕分けて、くじの画素ごとに照らすライトを選ぶ
        /// @return このフレームに照らすなら true（後の 3 段を続けて呼ぶ）
        bool Select(ID3D12GraphicsCommandList* cmdList, const ManyLightsInput& input);

        /// @brief 選んだライトへ影のレイを撃ち、光が届いたライトを覚える
        void Trace(ID3D12GraphicsCommandList* cmdList);

        /// @brief 光が届いたライトだけで画面の画素を照らす
        void Shade(ID3D12GraphicsCommandList* cmdList);

        /// @brief 前のフレームと重ね、まわりの画素とならして、2 枚の絵を仕上げる（ピクセルシェーダの読み取りの状態で終わる）
        void Denoise(ID3D12GraphicsCommandList* cmdList);

        /// @brief 今フレームに照らすか（Select が成功したか）
        bool IsDispatchedThisFrame() const { return dispatchedThisFrame_; }

        /// @brief 拡散の絵の SRV と実体
        D3D12_GPU_DESCRIPTOR_HANDLE GetDiffuseSRV() const { return textures_.GetSRVHandle(kSlotDiffuse); }
        GpuResource& GetDiffuse() { return textures_.Resource(kSlotDiffuse); }

        /// @brief 選んだライトのうち光が届いた割合の SRV と実体（くじの画素の大きさ）
        D3D12_GPU_DESCRIPTOR_HANDLE GetVisibleShareSRV() const { return textures_.GetSRVHandle(Current(kSlotVisibleShare)); }
        GpuResource& GetVisibleShare() { return textures_.Resource(Current(kSlotVisibleShare)); }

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
            kSlotDiffuseRest, kSlotSpecularRest, ///< くじの当たり外れを打ち消す分と、動いたライトの割合（くじの画素の大きさ）
            // ここから下は、前のフレームの分と今フレームの分の 2 枚ずつ
            kSlotVisibleShare,                            ///< 選んだライトのうち光が届いた割合（くじの画素の大きさ）
            kSlotDiffuseHistory = kSlotVisibleShare + 2,  ///< 重ねた拡散と、重ねた数
            kSlotSpecularHistory = kSlotDiffuseHistory + 2,
            kSlotDeviation = kSlotSpecularHistory + 2,    ///< 1 フレームぶんの明るさのばらつきと、直近の数フレームの明るさ
            kSlotHistoryGuide = kSlotDeviation + 2,       ///< 同じ面かを確かめる値
            kSlotCount = kSlotHistoryGuide + 2
        };

        enum WorkBufferSlot : uint32_t {
            kBufferTiles = 0, ///< ライトの届く升の一覧（[0] = 数）
            kBufferSamples,   ///< くじの画素ごとの、選んだライト
            kBufferRays,      ///< 影のレイの一覧（[0] = 数）
            kBufferCounts,    ///< 数えている途中の値
            kBufferArguments, ///< 間接ディスパッチの引数
            kBufferLightHistory, ///< 升ごとの、光が届いたライトの記録（前のフレームの分と今フレームの分の 2 本）
            kWorkBufferCount = kBufferLightHistory + 2
        };

        /// @brief 計算シェーダの種類
        enum PassSlot : uint32_t {
            kPassClassify = 0, kPassArguments, kPassSelect, kPassTrace, kPassLearn, kPassShade, kPassTemporal,
            kPassSpatial, kPassReference, kPassAccumulate, kPassCount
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

        /// @brief 画像の大きさ
        enum class TextureExtent : uint8_t { Screen, Sample };
        /// @brief 使う設定のときだけ持つ画像の種類
        enum class TextureUse : uint8_t { Always, Reference, Denoise };
        struct TextureDesc {
            uint32_t slot;
            const char* name;
            DXGI_FORMAT format;
            TextureExtent extent;
            TextureUse use;
        };

        bool EnsureTextures(uint32_t width, uint32_t height, uint32_t sampleWidth, uint32_t sampleHeight);

        /// @brief 2 枚ずつ持つ画像・バッファの、今フレームに書く方と前のフレームの方
        uint32_t Current(uint32_t slot) const { return slot + historyIndex_; }
        uint32_t Previous(uint32_t slot) const { return slot + (historyIndex_ ^ 1u); }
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
        void Learn(ID3D12GraphicsCommandList* cmdList);
        void Temporal(ID3D12GraphicsCommandList* cmdList);
        void Spatial(ID3D12GraphicsCommandList* cmdList);
        void WriteArguments(ID3D12GraphicsCommandList* cmdList, const ArgumentsRequest& request);
        void DispatchIndirect(ID3D12GraphicsCommandList* cmdList, uint32_t argumentOffset);
        void ShadeReference(ID3D12GraphicsCommandList* cmdList);
        void Accumulate(ID3D12GraphicsCommandList* cmdList);

        GraphicsCore* dxCommon_ = nullptr;
        DescriptorAllocator* descriptorAllocator_ = nullptr;
        AccelerationStructureManager* asMgr_ = nullptr;

        std::array<ComputePass, kPassCount> passes_;
#ifdef CORE_EDITOR
        /// @brief 画素デバッガの記録版の影のレイのパス（最初に使うときに作る。作れなければ nullptr）
        ComputePass* FindRecordTracePass();

        ShaderProgramCache* shaderProgramCache_ = nullptr;
        ComputePass recordTrace_;
        bool triedRecordTrace_ = false;
        bool hasRecordTrace_ = false;
#endif
        Microsoft::WRL::ComPtr<ID3D12CommandSignature> dispatchSignature_;
        D3D12_GPU_DESCRIPTOR_HANDLE areaLightMatrixSRV_{};    ///< 発光面の照明に使う表
        D3D12_GPU_DESCRIPTOR_HANDLE areaLightAmplitudeSRV_{};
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

        // 前のフレームとのつながり
        uint32_t historyIndex_ = 0;        ///< 今フレームに書く方の番号（0 / 1）
        bool denoises_ = false;            ///< 今フレームに重ねてならすか
        uint64_t lastLearnFrame_ = 0;      ///< 光が届いたライトを最後に覚えたフレーム（0 = 無し）
        uint64_t lastHistoryFrame_ = 0;    ///< 最後に重ねたフレーム（0 = 無し）
        ViewRays previousRays_{};
        Vector2 previousJitter_{};

        // お手本の表示
        uint32_t accumulatedFrames_ = 0;
        ManyLightsReference accumulatedReference_ = ManyLightsReference::Off;
        Matrix4x4 accumulatedView_{};
        float accumulatedZoom_[2] = {};
    };
}
