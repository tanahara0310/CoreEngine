#pragma once

#include <cstdint>
#include <memory>
#include <span>

#include "Graphics/RHI/IResizable.h"
#include "Graphics/RayTracing/Effect/RTEffectSet.h"

namespace CoreEngine
{
    class ShaderProgramCache;

    class GraphicsCore;
    class DescriptorAllocator;
    class SceneDepth;
    class SceneColorRead;
    class GBufferManager;
    class AccelerationStructureManager;
    class RTScene;
    class RTDebugSystem;
    class VertexAnimationDeformer;
    class FFTOceanManager;
    class WaterShoreFoam;
    class WaterShoreMeshDisplacement;
    class WaterRippleSimulation;
    class ClothSimulation;
    class DecalRenderer;
    class RainSystem;
    class Upscaler;
    class WaterObjectFoam;
    class WaterFoamPattern;
    class WaterWhitecapFoam;
    class WaterHeightQueryManager;
    class WaterQuery;
    class AtmosphereManager;
    class VolumetricCloudManager;
    class FogManager;
    class LightManager;
    struct WaterSurfaceData;
    struct RenderContext;

    /// @brief 描画ドメイン固有マネージャーの所有・初期化クラス
    /// @note シーン深度 / GBuffer / レイトレーシング等、
    /// GraphicsCore（D3D12インフラ層）から分離したレンダリングドメイン管理。
    /// リサイズ通知は Initialize で自分を GraphicsCore へ登録し、Shutdown / 破棄時に解除する。
    class RenderDomainContext : public IResizable {
    public:
        RenderDomainContext();
        ~RenderDomainContext() override; // 前方宣言型の unique_ptr デストラクタは .cpp に実装

        /// @brief 初期化
        /// @param dxCommon GraphicsCore（デバイス・DescriptorAllocator 取得用）
        /// @param width 初期ウィンドウ幅
        /// @param height 初期ウィンドウ高さ
        void Initialize(GraphicsCore* dxCommon, int32_t width, int32_t height,
            ShaderProgramCache* shaderProgramCache);

        /// @brief 水面の描画に使うもの（水面のレイトレの効果の組・FFT の海・泡・高さの問い合わせ）を、まだなら作る
        /// @details 水面のあるシーン（WaterSystem の初期化）が呼ぶ。作るまでは各 Get と RTEffectSet::Find が nullptr を返す。
        ///          一度作ったら Shutdown まで持つ。
        void EnsureWaterInitialized();

        /// @brief 布の揺れの計算を、まだなら作る（布の部品が呼ぶ）
        /// @return 計算に使えるなら true
        bool EnsureClothInitialized();

        /// @brief デカールを貼る計算を、まだなら作る（デカールの部品が呼ぶ）
        /// @return 使えるなら true
        bool EnsureDecalInitialized();

        /// @brief 雨の状態と描く計算を、まだなら作る（雨を使うシーンが呼ぶ）
        /// @return 使えるなら true
        bool EnsureRainInitialized();

        /// @brief 作ったレイトレの効果の State Object を別スレッドで作っていれば、全部の完成を待つ
        /// @details 起動の最後（窓を出す前）に呼ぶ。呼ばなくても最初のディスパッチの前に待つ。
        void WaitForRayTracingPipelines();

        /// @brief シャットダウン（GPU完了後に呼ぶこと）
        void Shutdown();

        /// @brief 画面の大きさ・描く大きさが変わったときの処理（IResizable）
        void OnWindowResize(int32_t displayWidth, int32_t displayHeight) override;

        /// @brief 超解像の設定に合わせて、シーンを描く大きさを決める
        /// @details 毎フレーム、コマンドを積み始める前に呼ぶ。変わったときだけ絵を作り直す
        void UpdateRenderScale();

        /// @brief 超解像の計算を、まだ無ければ作る
        /// @return 使えるなら true
        bool EnsureUpscaler();

        // ===== フレーム =====

        /// @brief 所有するマネージャ群を今フレームの RenderContext へ注入する
        /// @param context 注入先。該当フィールドのみ上書きする
        /// @details ドメインマネージャを 1 つ増やしたときに EngineSystem を編集せず済ませるための
        ///          唯一の注入点。以前は EngineSystem::ExecuteRenderPipeline に
        ///          `context.x = ctx ? ctx->GetX() : nullptr` が 12 行並んでいた。
        /// @note nullptr ガードは不要（RenderContext の各フィールドは nullptr 初期化済みで、
        ///       未生成のマネージャは .get() がそのまま nullptr を返す）
        void PopulateRenderContext(RenderContext& context);

        /// @brief 全 View の描画完了後に、所有するマネージャのフレーム状態を後始末する
        /// @param lightManager 大気の透過率変調の解除先（nullptr 可）
        /// @details フレーム有効化フラグを持つマネージャを増やしたときに、
        ///          EngineSystem 側へ機能名の分岐を書き足さずに済ませるための集約点。
        void EndFrame(LightManager* lightManager);

        // アクセッサ
        /// @brief メインシーンの深度（GBuffer が書き、各パスが読む。OffscreenRenderTarget の共有 DSV）
        SceneDepth* GetSceneDepth() { return sceneDepth_.get(); }
        /// @brief 半透明のシェーダが読む画面の色（シェーダーグラフの Scene Color）
        SceneColorRead* GetSceneColorRead() { return sceneColorRead_.get(); }
        GBufferManager* GetGBufferManager() { return gBufferManager_.get(); }
        const GBufferManager* GetGBufferManager()         const { return gBufferManager_.get(); }
        AccelerationStructureManager* GetAccelerationStructureManager() { return accelerationStructureManager_.get(); }
        RTScene* GetRTScene() { return rtScene_.get(); }
        /// @brief レイトレーシングの効果（型で引く）
        RTEffectSet& GetRTEffects() { return rtEffects_; }
#ifdef CORE_EDITOR
        /// @brief レイトレーシングのデバッグ表示の GPU 側
        RTDebugSystem* GetRTDebugSystem() { return rtDebug_.get(); }
#endif
        FFTOceanManager* GetFFTOceanManager() { return fftOceanManager_.get(); }
        WaterWhitecapFoam* GetWaterWhitecapFoam() { return waterWhitecapFoam_.get(); }
        WaterShoreFoam* GetWaterShoreFoam() { return waterShoreFoam_.get(); }
        WaterShoreMeshDisplacement* GetWaterShoreMeshDisplacement() { return waterShoreMeshDisplacement_.get(); }
        WaterRippleSimulation* GetWaterRippleSimulation() { return waterRippleSimulation_.get(); }
        ClothSimulation* GetClothSimulation() { return clothSimulation_.get(); }
        DecalRenderer* GetDecalRenderer() { return decalRenderer_.get(); }
        RainSystem* GetRainSystem() { return rainSystem_.get(); }
        WaterObjectFoam* GetWaterObjectFoam() { return waterObjectFoam_.get(); }
        /// @brief 泡の模様の画像（読めなかったら IsInitialized が false）
        const WaterFoamPattern* GetWaterFoamPattern() const { return waterFoamPattern_.get(); }
        /// @brief 水面の高さを聞く点の集まり（いつでもある。水面のマネージャを作るまでは結果が届かない）
        WaterQuery* GetWaterQuery() { return waterQuery_.get(); }
        WaterHeightQueryManager* GetWaterHeightQueryManager() { return waterHeightQueryManager_.get(); }
        AtmosphereManager* GetAtmosphereManager() { return atmosphereManager_.get(); }
        VolumetricCloudManager* GetVolumetricCloudManager() { return volumetricCloudManager_.get(); }
        FogManager* GetFogManager() { return fogManager_.get(); }

        // ===== 水の 1 フレームの状態 =====

        /// @brief このフレームの水面の状態と FFT の海の時刻を渡す（WaterSystem が毎フレーム呼ぶ）
        /// @param snapshot 主の水の状態（水面が無ければ nullptr）。所有者は WaterSystem
        /// @param otherSurfaces ほかの水の水面の状態。所有者は WaterSystem
        /// @param fftOceanTime FFT の海の時刻 [s]（水面の表示や波の方式の切り替えと関係なく進む）
        /// @warning WaterSystem の Finalize で必ず nullptr と空へ戻す
        void PublishWaterFrame(
            const WaterSurfaceData* snapshot, std::span<const WaterSurfaceData> otherSurfaces, float fftOceanTime)
        {
            waterSurfaceState_ = snapshot;
            otherWaterSurfaceStates_ = otherSurfaces;
            fftOceanSimulationTime_ = fftOceanTime;
        }

    private:
        GraphicsCore* dxCommon_ = nullptr; ///< リサイズ通知の登録解除に使う（非所有）
        ShaderProgramCache* shaderProgramCache_ = nullptr; ///< 水面のマネージャを後から作るときに使う（非所有）
        bool waterInitialized_ = false;    ///< 水面のマネージャを作ったか

        std::unique_ptr<SceneDepth>                   sceneDepth_;
        std::unique_ptr<SceneColorRead>               sceneColorRead_;
        std::unique_ptr<GBufferManager>               gBufferManager_;
        std::unique_ptr<AccelerationStructureManager> accelerationStructureManager_;
        std::unique_ptr<RTScene>                      rtScene_;  ///< TLAS に載せる物と材質の表
        std::unique_ptr<VertexAnimationDeformer>      vertexAnimationDeformer_;  ///< 揺れる植物の BLAS 用の頂点変形
        RTEffectSet                                   rtEffects_;  ///< レイトレーシングの効果（影・水面など）
#ifdef CORE_EDITOR
        std::unique_ptr<RTDebugSystem>                rtDebug_;  ///< レイトレーシングのデバッグ表示
#endif
        std::unique_ptr<FFTOceanManager> fftOceanManager_;
        std::unique_ptr<WaterWhitecapFoam> waterWhitecapFoam_;
        std::unique_ptr<WaterShoreFoam> waterShoreFoam_;
        std::unique_ptr<WaterShoreMeshDisplacement> waterShoreMeshDisplacement_;
        std::unique_ptr<WaterRippleSimulation> waterRippleSimulation_;
        std::unique_ptr<ClothSimulation> clothSimulation_;
        std::unique_ptr<DecalRenderer> decalRenderer_;
        std::unique_ptr<RainSystem> rainSystem_;
        std::unique_ptr<Upscaler> upscaler_;  ///< 超解像（初めて使うときに作る）
        std::unique_ptr<WaterObjectFoam> waterObjectFoam_;
        std::unique_ptr<WaterFoamPattern> waterFoamPattern_;
        std::unique_ptr<WaterQuery> waterQuery_;
        std::unique_ptr<WaterHeightQueryManager> waterHeightQueryManager_;
        std::unique_ptr<AtmosphereManager> atmosphereManager_;
        std::unique_ptr<VolumetricCloudManager> volumetricCloudManager_;
        std::unique_ptr<FogManager> fogManager_;

        /// @brief WaterSystem が渡した主の水の状態（非所有）
        const WaterSurfaceData* waterSurfaceState_ = nullptr;
        /// @brief WaterSystem が渡したほかの水の水面の状態（非所有）
        std::span<const WaterSurfaceData> otherWaterSurfaceStates_{};
        /// @brief FFT の海の時刻 [s]
        float fftOceanSimulationTime_ = 0.0f;
    };

} // namespace CoreEngine
