#pragma once

#include <d3d12.h>
#include <wrl.h>
#include <array>
#include <cstddef>
#include <cstdint>

#include "Graphics/RHI/Descriptor/UniqueDescriptor.h"
#include "Graphics/RHI/Resource/GpuResource.h"
#include "Graphics/RayTracing/Effect/RTEffect.h"
#include "Graphics/RayTracing/RTHitShading.h"
#include "Graphics/RayTracing/RayTracingDispatchInfo.h"
#include "Graphics/RayTracing/RayTracingOutputViewSet.h"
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
    class ShaderProgramCache;
    struct RTDenoiseGuides;
    template <typename T> class CVar;

    /// @brief 物の映り込みの調整値（実体は CVar "r.RTReflection.*"）
    struct RTReflectionSettings {
        float intensity = 1.0f;      ///< レイの結果を使う割合（0 = 空の映り込みだけ）
        float maxRoughness = 0.5f;   ///< これ以上の粗さの面では撃たない
        float roughnessFade = 0.1f;  ///< 粗さの上限の手前で、空の映り込みへ移す幅
        float maxDistance = 500.0f;  ///< レイの長さ [m]
        bool denoise = true;         ///< まわりの画素と前のフレームを使って、ざらざらをならす
        int maxHistoryFrames = 32;   ///< 前のフレームと重ねる数の上限（1 = 重ねない）
        float halfRateRoughness = 0.3f; ///< これ以上の粗さの面は 2x2 画素に 1 本だけ撃つ
        bool localLights = true;     ///< 映った物を点光源・スポット・エリアライトで照らす
    };

    /// @brief 物の映り込みのレイを撃つための入力
    struct RTReflectionInput {
        D3D12_GPU_DESCRIPTOR_HANDLE sceneDepthSRV{};
        D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSRV{};
        Matrix4x4 invViewProjection{};             ///< 深度からワールド座標を戻す行列
        Vector3 viewPosition{};                    ///< カメラの位置
        uint32_t width = 0;                        ///< 画面の幅
        uint32_t height = 0;                       ///< 画面の高さ
        Matrix4x4 viewMatrix{};                    ///< ビュー行列
        Matrix4x4 projection{};                    ///< 投影行列（ジッタ込み）
        Matrix4x4 viewProjection{};                ///< View * Projection（ジッタ込み）
        Vector2 jitterNdc{};                       ///< 今フレームのジッタ（NDC）
        Vector4 backgroundColor{};                 ///< 空が無いときに、当たらなかったレイが返す色（リニア）
        bool waterEnabled = false;                 ///< true なら水面より下の画素では撃たない
        float waterHeight = 0.0f;                  ///< 水面の高さ [m]
        float waterRegionCenterXZ[2] = {};         ///< 水面の範囲の中心
        float waterRegionHalfExtentXZ[2] = {};     ///< 水面の範囲の半分の幅
        // 濡れ跡のある面は粗さを下げてから映す（定数のアドレスが 0 なら、濡れ跡の無いシーン）
        D3D12_GPU_VIRTUAL_ADDRESS wetSurfaceConstants = 0; ///< DeferredLightingTechnique::WetSurfaceConstants
        D3D12_GPU_DESCRIPTOR_HANDLE swashWetnessSRV{};     ///< 浜を上がった膜の濡れ跡（0 = 読まない）
        D3D12_GPU_DESCRIPTOR_HANDLE motionVectorSRV{};     ///< G バッファの動き（a = 1 は動く物）
        RTHitShadingInput hitShading{};            ///< 当たった面を照らす値
        RTLocalLightInput localLights{};           ///< 当たった面を照らす点光源・スポット・エリアライト
    };

    /// @brief 半透明の物の前方描画が、自分でレイを撃つための定数（撃てないフレームは 0）
    struct RTForwardReflectionBinding {
        D3D12_GPU_VIRTUAL_ADDRESS constants = 0;  ///< RTForwardReflection.hlsli の gForwardReflection
        D3D12_GPU_VIRTUAL_ADDRESS hitShading = 0; ///< RTHitShading.hlsli の RTHitShadingConstants
    };

    /// @brief 物の映り込み（レイトレーシング反射）
    /// @details つやのある面の画素から、粗さに合わせて散らした向きへレイを撃ち（Trace）、
    ///          まわりの画素のレイを借りて混ぜ（Resolve）、前のフレームと重ね（Accumulate）、
    ///          残ったざらざらをならす（Blur）。
    ///          出力は画面の解像度で、rgb = 面に入ってくる光の明るさ / a = 空の映り込みを置き換える割合。
    class RTReflection : public RTEffect {
    public:
        bool Initialize(const RTEffectInitContext& init) override;
        void BeginFrame() override;
        void OnResize(uint32_t width, uint32_t height) override;

        /// @brief パイプラインが使える状態か
        bool IsInitialized() const { return initialized_; }

        /// @brief CVar r.RTReflection.Enabled の値
        static bool IsEnabledByCVar();

        /// @brief 有効の CVar r.RTReflection.Enabled（環境のコンポーネントのチェックと結ぶ）
        static CVar<bool>& EnabledCVar();

        /// @brief レイを撃って、明るさ・当たった距離・向きを書く
        /// @return 書いたら true
        bool Trace(ID3D12GraphicsCommandList* cmdList, const RTReflectionInput& input);

        /// @brief まわりの画素のレイを借りて混ぜる（r.RTReflection.Denoise が切なら何もしない）
        void Resolve(ID3D12GraphicsCommandList* cmdList, const RTDenoiseGuides& guides);

        /// @brief 前のフレームの結果と重ねる（r.RTReflection.Denoise が切なら何もしない）
        void Accumulate(ID3D12GraphicsCommandList* cmdList, const RTDenoiseGuides& guides);

        /// @brief 残ったざらざらをならして、ライティングが読む画像を書く
        void Blur(ID3D12GraphicsCommandList* cmdList, const RTDenoiseGuides& guides);

        /// @brief 今フレームにレイを撃ったか
        bool IsDispatchedThisFrame() const { return dispatchedThisFrame_; }

        /// @brief 半透明の物の前方描画に渡す、今フレームの定数
        const RTForwardReflectionBinding& GetForwardBinding() const { return forwardBinding_; }

        /// @brief 出力の SRV と実体
        D3D12_GPU_DESCRIPTOR_HANDLE GetOutputSRV() const { return textures_.GetSRVHandle(kSlotOutput); }
        GpuResource& GetOutput() { return textures_.Resource(kSlotOutput); }

        /// @brief 撃ったままの明るさと当たった距離（a の読み方は RTReflectionCommon.hlsli）の SRV と実体
        D3D12_GPU_DESCRIPTOR_HANDLE GetTraceSRV() const { return textures_.GetSRVHandle(kSlotTrace); }
        GpuResource& GetTrace() { return textures_.Resource(kSlotTrace); }

        /// @brief 借りて混ぜた後の明るさと当たった距離の SRV と実体
        D3D12_GPU_DESCRIPTOR_HANDLE GetResolvedSRV() const { return textures_.GetSRVHandle(kSlotResolved); }
        GpuResource& GetResolved() { return textures_.Resource(kSlotResolved); }

        /// @brief 前のフレームと重ねた後の明るさと重ねた数の SRV と実体
        D3D12_GPU_DESCRIPTOR_HANDLE GetHistorySRV() const { return textures_.GetSRVHandle(HistorySlot(historyIndex_)); }
        GpuResource& GetHistory() { return textures_.Resource(HistorySlot(historyIndex_)); }

        /// @brief 直近のディスパッチの診断情報
        const RayTracingDispatchInfo& GetDispatchInfo() const { return dispatchInfo_; }

        /// @brief 今の調整値（Trace の頭で CVar から取り込む）
        const RTReflectionSettings& GetSettings() const { return settings_; }

    private:
        /// @brief 画像のスロット
        enum TextureSlot : uint32_t {
            kSlotOutput = 0, kSlotTrace, kSlotDirection, kSlotResolved,
            kSlotHistoryA, kSlotHistoryB, kSlotGuideA, kSlotGuideB, kSlotWetSurface, kSlotCount
        };
        static constexpr uint32_t HistorySlot(uint32_t index) { return kSlotHistoryA + index; }
        static constexpr uint32_t GuideSlot(uint32_t index) { return kSlotGuideA + index; }

        /// @brief 仕分けのバッファの種類
        enum WorkBufferSlot : uint32_t {
            kBufferRays = 0,  ///< 撃つ画素の一覧（[0] = 数）
            kBufferTiles,     ///< 映り込みのある升の一覧（[0] = 数）
            kBufferCounts,    ///< 仕分けの途中で数える値
            kBufferTileAges,  ///< 升ごとの、空になってから書き直した回数
            kBufferArguments, ///< 間接ディスパッチの引数
            kWorkBufferCount
        };

        /// @brief uint の並びのバッファと、その読み書きのビュー
        struct WorkBuffer {
            GpuResource resource;
            UniqueDescriptor uav;
            UniqueDescriptor srv;
        };

        /// @brief 画素を通る視線の求め方（視線 = rayOrigin + 列 * rayStepX + 行 * rayStepY。奥行き 1m まで）
        struct ViewRays {
            Vector3 position{};
            Vector3 rayOrigin{};
            Vector3 rayStepX{};
            Vector3 rayStepY{};
        };
        static ViewRays BuildViewRays(const RTReflectionInput& input);

        /// @brief 計算シェーダ 1 本分のパイプライン
        struct ComputePass {
            RootSignatureManager rootSigMgr;
            Microsoft::WRL::ComPtr<ID3D12PipelineState> pipelineState;
            BindingTable bindings;
        };

        /// @brief シェーダ・ルートシグネチャ・パイプラインを作る
        bool CreatePass(ShaderProgramCache& cache, const wchar_t* shaderPath, const char* label,
            const ShaderBindingDecl* decls, size_t declCount, ComputePass& outPass);

        /// @brief 画像を全部そろえる
        bool EnsureTextures(uint32_t width, uint32_t height, bool wetSurface);

        /// @brief 大きさの違う画像を手放す（0 × 0 なら全部）
        void ReleaseTextures(uint32_t width, uint32_t height);

        /// @brief 仕分けのバッファを全部そろえる
        bool EnsureWorkBuffers(uint32_t width, uint32_t height);

        /// @brief 仕分けのバッファを手放す
        void ReleaseWorkBuffers();

        /// @brief 半透明の物の前方描画に渡す定数を UploadRing に置く
        void BuildForwardBinding(const RTReflectionInput& input, float pixelsPerTangent);

        /// @brief 濡れ跡のある面の粗さを下げた画像を書き、後の段が読む面の値をそれに替える
        void ApplyWetness(ID3D12GraphicsCommandList* cmdList, const RTReflectionInput& input);

        /// @brief 画素を仕分けて、撃つ画素と升の一覧と、起動の引数を書く
        void Classify(ID3D12GraphicsCommandList* cmdList, const RTReflectionInput& input);

        /// @brief 映り込みのある升の数だけグループを起動する（パイプラインと結線を済ませてから呼ぶ）
        void DispatchTiles(ID3D12GraphicsCommandList* cmdList);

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

        ComputePass wetnessPass_;
        ComputePass classifyPass_;
        ComputePass argumentsPass_;
        ComputePass tracePass_;
        ComputePass resolvePass_;
        ComputePass temporalPass_;
        ComputePass blurPass_;
        bool initialized_ = false;

        RayTracingOutputViewSet textures_;
        D3D12_GPU_DESCRIPTOR_HANDLE surfaceSRV_{}; ///< 今フレームの、面の法線と粗さ（G バッファか、濡れを反映した画像）
        std::array<WorkBuffer, kWorkBufferCount> workBuffers_;
        uint32_t workBufferWidth_ = 0;
        uint32_t workBufferHeight_ = 0;
        Microsoft::WRL::ComPtr<ID3D12CommandSignature> dispatchSignature_;
        Microsoft::WRL::ComPtr<ID3D12Resource> rayCountReadback_; ///< 撃った本数の読み戻し（デバッグ窓の表示用）
        const uint32_t* rayCountData_ = nullptr;
        RTReflectionSettings settings_;
        RayTracingDispatchInfo dispatchInfo_{};
        bool dispatchedThisFrame_ = false;
        D3D12_GPU_VIRTUAL_ADDRESS constantsAddress_ = 0; ///< 今フレームの定数（3 本で共用）
        RTForwardReflectionBinding forwardBinding_{};    ///< 今フレームの、半透明の物の前方描画に渡す定数
        uint32_t frameCount_ = 0;                        ///< 乱数の列を進める番号

        uint32_t historyIndex_ = 0;          ///< いちばん新しい結果を持つ方の番号（0 / 1）
        bool hasHistory_ = false;            ///< 重ねた結果を持っているか
        uint64_t lastHistoryFrame_ = 0;      ///< 最後に重ねたフレームの番号
        ViewRays previousRays_{};            ///< 前のフレームの視線
        Matrix4x4 previousViewProjection_{}; ///< 前のフレームの View * Projection
        Vector2 previousJitter_{};           ///< 前のフレームのジッタ
    };
}
