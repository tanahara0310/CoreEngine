#pragma once

#include <d3d12.h>
#include <wrl.h>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "Graphics/Light/LightChangeTracker.h"
#include "Graphics/RayTracing/Effect/RTEffect.h"
#include "Graphics/RayTracing/GI/DDGIVolumeGpu.h"
#include "Graphics/RayTracing/RayTracingDispatchInfo.h"
#include "Graphics/RayTracing/RayTracingHitData.h"
#include "Graphics/RayTracing/RayTracingOutputViewSet.h"
#include "Graphics/Render/GBuffer/GBufferDrawers.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/Shader/ShaderBindingContract.h"
#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector3.h"

namespace CoreEngine
{
    class GraphicsCore;
    class DescriptorAllocator;
    class AccelerationStructureManager;
    class PipelineStateManager;
    class GpuTimestampProfiler;
    class LightManager;
    class RTScene;
    struct RenderContext;
    struct RTHitShadingInput;
    template <class T> class CVar;

    /// @brief 動く光の照り返し（DDGI）の調整値（実体は CVar "r.DDGI.*"）
    struct DDGISettings {
        bool enabled = false;                ///< 点を測る（入れたときに画像を作る）
        float probeSpacing = 1.5f;           ///< 段 0 の点の間隔 [m]
        int cascadeCount = 3;                ///< カメラに付いて動く入れ物の段の数
        float cascadeRatio = 3.0f;           ///< 1 つ外の段の点の間隔の倍率
        Vector3 updateFrames{ 3.0f, 8.0f, 8.0f }; ///< 段ごとに全部の点を測り直すのにかけるフレームの数
        int raysPerProbe = 128;              ///< 1 点のレイの本数
        int probesPerFrame = 4096;           ///< 1 フレームに測る点の数の上限
        float hysteresis = 0.97f;            ///< 前の値を残す割合
        float changeThreshold = 0.03f;       ///< 画素ごとの最近の平均と前の値の差の和が、明るさの和のこの割合を超えた点は大きく変わったとみなす
        float changeHysteresis = 0.75f;      ///< 大きく変わった点で前の値を残す割合
        int resetPasses = 2;                 ///< 点を全部戻したフレームに、全部の点を測る回数
        int catchUpFrames = 180;             ///< ライトか光る物が変わったときに点を多く測るフレームの数（0 = 追いつかない）
        Vector3 catchUpUpdateFrames{ 1.0f, 2.0f, 2.0f }; ///< 追いつく間の、段ごとに全部の点を測り直すのにかけるフレームの数
        int catchUpProbesPerFrame = 8192;    ///< 追いつく間の、1 フレームに測る点の数の上限
        float catchUpHysteresis = 0.75f;      ///< 追いつく間の、前の値を残す割合
        float catchUpAngleDegrees = 1.0f;    ///< 追いつくライトの向きの変化 [度]
        float catchUpDistance = 0.25f;       ///< 追いつくライトの位置と届く距離・光る物の位置と大きさの変化 [m]
        float catchUpRadianceRatio = 0.05f;  ///< 追いつくライトの色×強さ・光る物の光る色の変化の割合
        float maxRayDistance = 200.0f;       ///< レイの長さ [m]
        float normalBias = 0.1f;             ///< 読む位置を法線へずらす量（点の間隔に対する割合）
        float viewBias = 0.2f;               ///< 読む位置を視点へずらす量（点の間隔に対する割合）
        float intensity = 1.0f;              ///< 照り返しの強さ
        bool localLights = true;             ///< 点光源・スポット・エリアの光も照り返しに入れる
        bool visibilityRays = true;          ///< 壁の向こうか言い切れない点だけ、読む位置から点へレイを撃って見えるかを決める
        bool halfResolution = true;          ///< 画面の画素ごとに読む照り返しを、縦横半分の解像度で読む
        float backfaceRatio = 0.25f;         ///< 裏に当たったレイがこの割合を超えた点は物に埋まっているとみなす
        bool relocation = true;              ///< 埋まった点と面に近すぎる点を外へずらす
        bool classification = true;          ///< 埋まった点と、まわりに面が無い点を使わない
        float minSurfaceRatio = 0.2f;        ///< 点を面から離す距離（点の間隔に対する割合）
        bool debugProbes = false;            ///< 点を球で描く
        float debugProbeRadius = 0.12f;      ///< 球の半径（点の間隔に対する割合）
        int debugProbeCascade = 0;           ///< 点の球を描く段
        bool debugProbeChange = false;       ///< 大きく変わって速く混ぜている点の球を黄色で描く
        int debugView = 0;                   ///< 遅延ライティングの表示（0 = 通常 / 1 = 環境光の拡散の明るさだけ / 2 = 読んでいる段）
    };

    /// @brief 点の画像の種類（デバッグ窓が中間結果として読む）
    enum class DDGIProbeImage : uint32_t {
        Irradiance, ///< 照り返し（八面体に畳んだ 8 × 8）
        Distance,   ///< 点から見た距離（八面体に畳んだ 16 × 16）
        ProbeData,  ///< 点の状態（ずらした量と測った回数）
    };

    /// @brief 照らす側が点の画像を直接読むための資源（入れ物の段の数が 0 なら読まない）
    struct DDGILightingResources {
        DDGIVolumeGpu volume{};                   ///< 点の入れ物
        D3D12_GPU_DESCRIPTOR_HANDLE irradiance{}; ///< 点の照り返しの SRV
        D3D12_GPU_DESCRIPTOR_HANDLE distance{};   ///< 点から見た距離の SRV
        D3D12_GPU_DESCRIPTOR_HANDLE probeData{};  ///< 点の状態の SRV
    };

    /// @brief 動く光の照り返し（DDGI）
    /// @details 格子に並べた点から全方向へレイを撃ち、当たった面の明るさと距離を
    ///          点ごとの小さな画像（八面体に畳んだ照り返しと距離）へ少しずつ混ぜる。
    ///          当たった面の環境光には前のフレームの点の値を使い、跳ね返りを重ねる。
    ///          点の入れ物はカメラを中心に段を重ね（外の段ほど粗い）、カメラが点の間隔より動くと
    ///          段ごとに格子を 1 列ずつずらし、新しく入った端の点だけを測り直す。
    ///          画素ごとの明るさの最近の数回の平均が前の値から離れた点は、測り始めと同じ平均の取り方に戻して速く追う。
    ///          点の画像へ書く値は確率で丸め、何度も混ぜても半精度の丸めで値が偏らないようにする。
    ///          シーンを組み直したら全部の点を戻し、そのフレームのうちに全部の点を決まった回数だけ測る。
    ///          毎フレーム Update を 1 回呼ぶ（ビューが複数あっても 1 回）。
    ///          照らす側はビューごとに SampleScreen で画素ごとの照り返しを画面の画像へ書き、その画像を読む。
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

        /// @brief 有効の CVar r.DDGI.Enabled（環境のコンポーネントのチェックと結ぶ）
        static CVar<bool>& EnabledCVar();

        /// @brief このフレームの点を測って混ぜる（同じフレームに 2 回呼んでも 1 回だけ撃つ）
        /// @param frameNumber  フレームの通し番号
        /// @param viewPosition 入れ物の中心にするカメラの位置（nullptr なら入れ物を動かさない）
        /// @param sceneLoadCount シーンを組み直した回数（変わったら点の値を持ち越さずに測り直す）
        /// @param lights       ライト（変わったら決めたフレームの間だけ点を多く測る。nullptr なら見ない）
        /// @param scene        光る物を集めるレイトレーシングのシーン（光る物が変わったときもライトと同じく点を多く測る。nullptr なら見ない）
        /// @param hitShading   当たった面を照らす入力（enabled = false なら撃たない）
        /// @param profiler     段ごとの GPU 時間を測る先（nullptr なら測らない）
        void Update(ID3D12GraphicsCommandList* cmdList, uint64_t frameNumber, const Vector3* viewPosition,
            uint64_t sceneLoadCount, const LightManager* lights, const RTScene* scene, const RTHitShadingInput& hitShading,
            GpuTimestampProfiler* profiler);

        /// @brief 点の画像がそろっていて、1 回以上測ったか
        bool HasProbes() const { return texturesReady_ && hasUpdated_; }

        /// @brief このフレームに点を測り終え、照らす側が点の画像を読めるか
        bool IsReadyForLighting(uint64_t frameNumber) const
        {
            return HasProbes() && lastUpdateFrame_ == frameNumber
                && dispatchInfo_.status == RayTracingDispatchStatus::Dispatched;
        }

        /// @brief 画面の画素ごとに点の照り返しを読み、画面の画像へ書く（IsReadyForLighting のフレームだけ書く）
        /// @details 画像は rgb = 照り返し（強さを掛ける前）/ a = 使った割合（0 = 入れ物の外か背景）。
        ///          画像の大きさは画面と同じか、r.DDGI.HalfResolution のときは縦横半分。
        ///          r.DDGI.Debug.View が 2 のときは rgb に段ごとの割合を書く。書いた画像はピクセルシェーダが読める状態で終わる。
        /// @param sceneDepthSRV      画面の深度
        /// @param normalRoughnessSRV G バッファの法線
        /// @param invViewProjection  View * Projection の逆行列
        /// @param viewPosition       カメラの位置
        /// @param width              画面の幅
        /// @param height             画面の高さ
        /// @param hitTables          材質の表（レイがアルファで抜ける所を通り抜ける）
        /// @return 書いたら true
        bool SampleScreen(ID3D12GraphicsCommandList* cmdList, uint64_t frameNumber,
            D3D12_GPU_DESCRIPTOR_HANDLE sceneDepthSRV, D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSRV,
            const Matrix4x4& invViewProjection, const Vector3& viewPosition, uint32_t width, uint32_t height,
            const RTHitTableIndices& hitTables);

        /// @brief 画面の画像の SRV と本体（SampleScreen が true を返したフレームだけ有効）
        D3D12_GPU_DESCRIPTOR_HANDLE GetScreenSRV() const { return textures_.GetSRVHandle(kSlotScreen); }
        GpuResource& GetScreen() { return textures_.Resource(kSlotScreen); }

        /// @brief 画面の画像を使えない所（前方描画・レイが当たった面）が点の画像を直接読むための資源
        /// @details IsReadyForLighting のフレームだけ入れ物の段の数が 1 以上になる。点の画像はどのシェーダからも読める状態にある
        DDGILightingResources GetLightingResources(uint64_t frameNumber) const;

        /// @brief 点の画像の本体と SRV（HasProbes のときだけ中身がある）
        GpuResource& GetProbeImage(DDGIProbeImage image) { return textures_.Resource(ToSlot(image)); }
        D3D12_GPU_DESCRIPTOR_HANDLE GetProbeImageSRV(DDGIProbeImage image) const { return textures_.GetSRVHandle(ToSlot(image)); }

        /// @brief 直近の更新の診断情報
        const RayTracingDispatchInfo& GetDispatchInfo() const { return dispatchInfo_; }

        /// @brief 今の調整値（Update の頭で CVar から取り込む）
        const DDGISettings& GetSettings() const { return settings_; }

    private:
        /// @brief 画像のスロット
        enum Slot : uint32_t {
            kSlotIrradiance, kSlotDistance, kSlotProbeData, kSlotRayData, kSlotDistanceWeights, kSlotScreen, kSlotCount
        };

        /// @brief 1 本のコンピュートシェーダのパイプライン
        struct ComputePipeline {
            RootSignatureManager rootSignature;
            Microsoft::WRL::ComPtr<ID3D12PipelineState> pipelineState;
            BindingTable bindings;
        };

        /// @brief 点の画像の種類からスロットを引く
        static constexpr Slot ToSlot(DDGIProbeImage image)
        {
            switch (image) {
            case DDGIProbeImage::Distance: return kSlotDistance;
            case DDGIProbeImage::ProbeData: return kSlotProbeData;
            default: return kSlotIrradiance;
            }
        }

        /// @brief CVar（"r.DDGI.*"）の値を settings_ へ取り込む
        void SyncSettingsFromCVars();

        /// @brief settings_ とカメラの位置から点の入れ物の定数を作る（格子を動かした段は残す範囲を決める）
        void BuildVolume(const Vector3* viewPosition);

        /// @brief 画像を作る（大きさが同じなら何もしない）
        bool EnsureTextures();

        /// @brief コンピュートシェーダのパイプラインを作る
        bool CreateComputePipeline(const RTEffectInitContext& init, const wchar_t* file, const char* name,
            const ShaderBindingDecl* decls, size_t declCount, bool hitShading, ComputePipeline& out);

        /// @brief 点の球を描くパイプラインを作る
        bool CreateProbeDebugPipeline(const RTEffectInitContext& init);

        /// @brief 点の状態を「まだ測っていない」に戻す
        /// @param all true = 全部の点 / false = 格子を動かした段の、新しく入った点だけ
        void ResetProbes(ID3D12GraphicsCommandList* cmdList, bool all);

        /// @brief ライトか光る物が基準から変わったら追いつきを始め、このフレームが追いつく間かを返す
        /// @param scene     光る物を集めるシーン（nullptr なら光る物は無いものとして比べる）
        /// @param fullReset 全部の点を戻したフレームか（全部を測り直すので追いつきを止める）
        bool AdvanceCatchUp(const LightManager* lights, const RTScene* scene, bool fullReset);

        /// @brief 1 フレームに測る点の数の、追いつく間を含めた上限
        int MaxProbesPerFrame() const;

        /// @brief 点を測って混ぜる 1 回分（点の置き場所と使うかを決める → レイを撃つ → 照り返しと距離へ混ぜる）を積む
        /// @param constantsAddress DDGIUpdateConstants を置いた場所
        /// @param updateCount      測る点の数
        /// @param profiler         段ごとの GPU 時間を測る先（nullptr なら測らない）
        void DispatchProbeUpdate(ID3D12GraphicsCommandList* cmdList, D3D12_GPU_VIRTUAL_ADDRESS constantsAddress,
            D3D12_GPU_VIRTUAL_ADDRESS volumeAddress, D3D12_GPU_VIRTUAL_ADDRESS hitShadingAddress,
            uint32_t updateCount, GpuTimestampProfiler* profiler);

        /// @brief 点を球で G バッファへ描く
        void DrawGBuffer(const RenderContext& context) override;

        GraphicsCore* dxCommon_ = nullptr;
        DescriptorAllocator* descriptorAllocator_ = nullptr;
        AccelerationStructureManager* asMgr_ = nullptr;

        ComputePipeline probeStatePipeline_;
        ComputePipeline tracePipeline_;
        ComputePipeline distanceWeightsPipeline_;
        ComputePipeline blendIrradiancePipeline_;
        ComputePipeline blendDistancePipeline_;
        ComputePipeline resetPipeline_;
        ComputePipeline screenPipeline_;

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

        /// @brief 1 段の格子の置き場所と測る順番
        struct CascadeState {
            int32_t base[3] = { 0, 0, 0 }; ///< 格子 (0,0,0) の位置（点の間隔の何個分か）
            uint32_t nextProbe = 0;        ///< 次のフレームに測る最初の点（段の中の番号）
            Vector4 keepMin{};             ///< 戻すときに値を残す格子の範囲の下端
            Vector4 keepMax{};             ///< 戻すときに値を残す格子の範囲の上端（含まない）
        };

        DDGISettings settings_;
        DDGIVolumeGpu volume_{};
        std::array<CascadeState, DDGIVolumeGpu::kMaxCascades> cascades_{};
        bool cascadesPlaced_ = false;     ///< 格子の置き場所を一度決めたか
        bool needsScrollReset_ = false;   ///< 格子を動かした段があり、新しく入った点を戻す
        float appliedSpacing_ = 0.0f;
        float appliedCascadeRatio_ = 0.0f;
        uint32_t appliedCascadeCount_ = 0;
        uint64_t lastUpdateFrame_ = UINT64_MAX;
        uint64_t appliedSceneLoadCount_ = 0; ///< 点の値を測ったシーンの、組み直した回数
        uint32_t rotationSeed_ = 0;       ///< レイの向きを回す乱数と、半精度へ書く値を丸める乱数の列の番号
        LightChangeTracker lightTracker_; ///< 追いつきを始めるライトと光る物の変化を見る
        std::vector<EmissiveSource> emissiveSources_; ///< このフレームの光る物（毎フレーム集め直す）
        uint32_t catchUpFramesLeft_ = 0;  ///< 点を多く測る残りのフレーム
        RayTracingDispatchInfo dispatchInfo_{};
    };
}
