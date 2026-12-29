#pragma once
#include <span>
#include <string>
#include <d3d12.h>

#include "Graphics/Render/FrameBlackboard.h"
#include "Graphics/Render/RenderTarget/RenderTargetNames.h"
#include "Graphics/Render/RenderViewType.h"
#include "Graphics/Water/WaterSurfaceData.h"

namespace CoreEngine
{
    /// @brief View ごとの Graph 実行設定
    struct RenderViewSettings {
        RenderViewType viewType = RenderViewType::GameView;
        bool enableSSAO = true;
        bool enableRTShadow = true;
        bool enablePostEffect = true;
        bool enableBackBuffer = true;
        std::string sceneColorTargetName = RenderTargetNames::SceneColor;
    };

    class GraphicsCore;
    class RenderManager;
    class RayTracingSubsystem;
    class SceneManager;
    class ModelManager;
    class PostEffectManager;
    class RenderingTechniqueManager;
    class LightManager;
    class RenderTargetManager;
    class GBufferManager;
    class AccelerationStructureManager;
    class RTScene;
    class RTDebugSystem;
    class VertexAnimationDeformer;
    class RTEffectSet;
    class FFTOceanManager;
    class WaterShoreFoam;
    class WaterShoreMeshDisplacement;
    class WaterRippleSimulation;
    class ClothSimulation;
    class DecalRenderer;
    class RainSystem;
    class Upscaler;
    class WaterObjectFoam;
    class WaterWhitecapFoam;
    class WaterHeightQueryManager;
    class AtmosphereManager;
    class VolumetricCloudManager;
    class FogManager;
    class FrameViews;
    class SceneDepth;
    class SceneColorRead;
    class GpuTimestampProfiler;
    /// @brief レンダリングパスのコンテキスト情報
    struct RenderContext {
        GraphicsCore* dxCommon = nullptr;
        /// @brief 今フレームの記録先コマンドリスト
        /// @details パスは必ずこれを使うこと。dxCommon->GetCommandList() を各自で呼ぶと
        ///          「どのコマンドリストへ積むか」の決定がパスの数だけ分散し、
        ///          将来コマンドリストを複数化（アップロード分離・並列記録・async compute）
        ///          した瞬間に全パスが誤ったリストへ積む。供給側を一箇所に固定するための入口。
        ///          代入は EngineSystem::ExecuteRenderPipeline のコンテキスト構築で 1 回だけ。
        ID3D12GraphicsCommandList* cmdList = nullptr;
        RenderManager* renderManager = nullptr;
        RayTracingSubsystem* rayTracingSubsystem = nullptr;
        SceneManager* sceneManager = nullptr;
        PostEffectManager* postEffectManager = nullptr;
        RenderingTechniqueManager* renderingTechniqueManager = nullptr; ///< レンダリング技術管理（SSAO・TAA等）
        LightManager* lightManager = nullptr;
        RenderTargetManager* renderTargetManager = nullptr;
        GBufferManager* gBufferManager = nullptr;  ///< G-Buffer管理（Deferred）
        AccelerationStructureManager* accelerationStructureManager = nullptr; ///< DXR 加速構造管理
        RTScene* rtScene = nullptr; ///< レイトレーシングのシーン（TLAS に載せた物と材質の表）
        RTDebugSystem* rtDebug = nullptr; ///< レイトレーシングのデバッグ表示（エディタ版だけ。ほかは nullptr）
        VertexAnimationDeformer* vertexAnimationDeformer = nullptr; ///< 揺れる植物の形を BLAS 用に作る CS
        RTEffectSet* rtEffects = nullptr; ///< レイトレーシングの効果（影・水面など。FindRTEffect で型で引く）
        FFTOceanManager* fftOceanManager = nullptr; ///< FFT Ocean 波面生成マネージャー
        WaterWhitecapFoam* waterWhitecapFoam = nullptr; ///< 沖の白波の泡（FFT の参照格子の上の蓄積）
        WaterShoreFoam* waterShoreFoam = nullptr; ///< 岸の泡（カメラの周りの範囲）
        WaterShoreMeshDisplacement* waterShoreMeshDisplacement = nullptr; ///< 岸の細かい格子の頂点の変位
        WaterRippleSimulation* waterRippleSimulation = nullptr; ///< 水の波紋（カメラの前に置いた 3 段の格子）
        ClothSimulation* clothSimulation = nullptr; ///< 布の揺れ（布の部品が初めて動くまで nullptr）
        DecalRenderer* decalRenderer = nullptr; ///< デカールを貼る計算（デカールの部品が初めて有効になるまで nullptr）
        RainSystem* rainSystem = nullptr; ///< 雨の状態と描く計算（雨を使うシーンを開くまで nullptr）
        Upscaler* upscaler = nullptr; ///< 超解像（初めて使うまで nullptr）
        WaterObjectFoam* waterObjectFoam = nullptr; ///< 物がかき回した所の泡と流れ（カメラの前に置いた格子）
        WaterHeightQueryManager* waterHeightQueryManager = nullptr; ///< 水面の高さの問い合わせ（GPU で評価して読み戻す）
        AtmosphereManager* atmosphereManager = nullptr; ///< 大気散乱管理（LUT生成・太陽情報）
        VolumetricCloudManager* volumetricCloudManager = nullptr; ///< ボリューメトリック雲管理（ノイズ生成・雲合成）
        FogManager* fogManager = nullptr; ///< 高さフォグ管理（設定保持・SceneColor 合成）
        /// @brief 今フレームの全ビュー（フレーム先頭で確定した不変スナップショット）
        /// @details 描画・カリング・深度復元・RT はすべてここから行列を取ること。
        ///          カメラを直接読みに行くと読み取り時刻で値が変わり、パスごとに
        ///          違う行列を使う事故（SSAO の黒斑）が起きる。
        const FrameViews* frameViews = nullptr;
        SceneDepth* sceneDepth = nullptr; ///< メインシーン深度（GBuffer が書き、各パスは Blackboard の SceneDepth 経由で読む）
        SceneColorRead* sceneColorRead = nullptr; ///< 半透明のシェーダが読む画面の色（シェーダーグラフの Scene Color）
        FrameBlackboard* frameBlackboard = nullptr; ///< フレーム内共有リソースの論理名管理
        ModelManager* modelManager = nullptr; ///< モデル資産管理（BLAS 遅延ビルド用）
        GpuTimestampProfiler* gpuProfiler = nullptr; ///< パス別 GPU/CPU タイミング計測（nullptr の場合は計測しない）
        const WaterSurfaceData* waterSurfaceState = nullptr; ///< 現在フレームの主の水の状態（水面不在なら nullptr）
        std::span<const WaterSurfaceData> otherWaterSurfaceStates{}; ///< ほかの水の水面の状態（水面の高さの問い合わせが読む）
        float fftOceanSimulationTime = 0.0f; ///< FFT Ocean のシミュレーション時刻（水面の表示状態と独立）
        RenderViewSettings viewSettings{}; ///< 現在の View 種別と有効化するパス群設定
        uint64_t frameNumber = 0; ///< フレーム通し番号（フレーム内 1 回実行パスのガードに使う）
    };

    class RenderGraphBuilder;

    /// @brief レンダーパスの挿入フェーズ
    /// @details パスの登録位置を示す論理フック。同一フェーズ内は priority（小さいほど先）、
    ///          同 priority は登録順。実行順とバリアは最終的に RenderGraph が
    ///          DeclareResources の宣言から導出するため、フェーズは「宣言順の骨格」を決める。
    ///          ユーザー定義パスはエンジンコードを編集せず任意フェーズへ挿入できる。
    enum class RenderPassPhase : uint32_t {
        FrameSetup = 0, ///< LUT 生成・波面計算などフレーム前処理（compute 中心）
        Shadow,         ///< シャドウマップ生成
        GBuffer,        ///< G-Buffer 蓄積
        PreLighting,    ///< SSAO / RTShadow / Caustics などライティング前処理
        Lighting,       ///< Deferred ライティング
        PostLighting,   ///< AerialPerspective などライティング直後の合成
        Sky,            ///< SkyBox / 大気
        Water,          ///< 水面（Snapshot 複製 → RT 屈折 → 水面合成）。水面は深度も書く
        Transparent,    ///< 透明オブジェクト（水面の後。水面より奥の部分は水面の深度で隠れる）
        PostProcess,    ///< ポストエフェクト
        Overlay,        ///< Sprite / UI / デバッグ描画
        Final,          ///< BackBuffer への最終出力
    };

    /// @brief レンダリングパスの基底クラス
    /// @details パス分離契約: ①DeclareResources で宣言したリソース以外に触れない
    ///          ②残留グローバル状態を変更しない ③FrameBlackboard への登録は Graph 構築前のみ
    ///          ④他パスとの実行順に関する仮定を書かない（順序は宣言した依存からのみ導出される）
    class RenderPass {
    public:
        virtual ~RenderPass() = default;

        /// @brief パス名を取得
        /// @return パス名
        virtual const char* GetName() const = 0;

        /// @brief Graph 構築時に自身の Read / Write リソースを宣言する
        /// @details RenderPipeline はこの宣言のみから依存・実行順・バリアを導出する。
        ///          パス追加時にパイプライン側の編集を不要にするための自己記述ポイント。
        /// @param builder Read / Write 宣言を受け取るビルダー
        /// @param context レンダリングコンテキスト（View 設定による宣言分岐に使用）
        virtual void DeclareResources(
            [[maybe_unused]] RenderGraphBuilder& builder,
            [[maybe_unused]] const RenderContext& context) {
        }

        /// @brief Graph 構築前に View 依存の自身の設定を更新する
        /// @details 出力先ターゲット名の切り替えなど、旧 ConfigurePassesForView の移設先。
        /// @param context レンダリングコンテキスト
        virtual void ConfigureForView([[maybe_unused]] const RenderContext& context) {}

        /// @brief この View でパスを Graph へ登録するかを判定する
        /// @param view 現在の View 設定
        /// @return 登録する場合 true
        virtual bool IsEnabledForView([[maybe_unused]] const RenderViewSettings& view) const { return true; }

        /// @brief パスのセットアップ（リソース準備など）
        /// @param context レンダリングコンテキスト
        virtual void Setup([[maybe_unused]] const RenderContext& context) {}

        /// @brief パスの実行
        /// @param context レンダリングコンテキスト
        virtual void Execute(const RenderContext& context) = 0;

        /// @brief パスのクリーンアップ（リソース解放など）
        /// @param context レンダリングコンテキスト
        virtual void Cleanup([[maybe_unused]] const RenderContext& context) {}

        /// @brief パスが有効かどうか
        /// @return 有効な場合true
        virtual bool IsEnabled() const { return enabled_; }

        /// @brief パスの有効/無効を設定
        /// @param enabled 有効にする場合true
        void SetEnabled(bool enabled) { enabled_ = enabled; }

    protected:
        bool enabled_ = true;
    };
}
