#include "pch.h"
#include "DefaultRenderPipelineBuilder.h"

#include "Graphics/Render/Pass/RenderPipeline.h"
#include "Graphics/RayTracing/Effect/RTEffectRegistry.h"
#include "Graphics/Render/RenderTarget/RenderTargetNames.h"

// レンダーパス（具象型を知るのはこの翻訳単位だけ）
#include "Graphics/Render/Pass/ASBuildPass.h"
#include "Graphics/Render/Pass/ClothPass.h"
#include "Graphics/Render/Pass/GBufferPass.h"
#include "Graphics/Render/Pass/DecalPass.h"
#include "Graphics/Render/Pass/RainDropPass.h"
#include "Graphics/Render/Pass/RainMapPass.h"
#include "Graphics/Render/Pass/RainSurfacePass.h"
#include "Graphics/Render/Pass/HiZOcclusionPass.h"
#include "Graphics/Render/Pass/SSAOPass.h"
#include "Graphics/Render/Pass/TAAPass.h"
#include "Graphics/Render/Pass/CASPass.h"
#include "Graphics/Render/Pass/DeferredLightingPass.h"
#include "Graphics/Render/Pass/WaterShoreFoamPass.h"
#include "Graphics/Render/Pass/FFTOceanPass.h"
#include "Graphics/Render/Pass/WaterHeightQueryPass.h"
#include "Graphics/Render/Pass/WaterObjectFoamPass.h"
#include "Graphics/Render/Pass/WaterRipplePass.h"
#include "Graphics/Render/Pass/WaterShoreMeshDisplacementPass.h"
#include "Graphics/Render/Pass/AtmosphereLUTPass.h"
#include "Graphics/Render/Pass/AerialPerspectivePass.h"
#include "Graphics/Render/Pass/CloudShadowMapPass.h"
#include "Graphics/Render/Pass/VolumetricCloudNoisePass.h"
#include "Graphics/Render/Pass/VolumetricCloudPass.h"
#include "Graphics/Render/Pass/GodRayPass.h"
#include "Graphics/Render/Pass/FogPass.h"
#include "Graphics/Render/Pass/VolumetricFogPass.h"
#include "Graphics/Render/Pass/WaterCausticsPass.h"
#include "Graphics/Render/Pass/GeometryPass.h"
#include "Graphics/Render/Pass/SceneColorCopyPass.h"
#include "Graphics/Render/Pass/SceneDepthCopyPass.h"
#include "Graphics/Render/Pass/WaterSurfacePass.h"
#include "Graphics/Render/Pass/LightGridPass.h"
#include "Graphics/Render/Pass/UpscaleMotionPass.h"
#include "Graphics/Render/Pass/UpscalePass.h"
#include "Graphics/Render/Pass/PostEffectPass.h"
#include "Graphics/Render/Pass/BackBufferPass.h"
#ifdef CORE_EDITOR
#include "Graphics/Render/Pass/RTDebugPass.h"
#endif

namespace CoreEngine
{
    void DefaultRenderPipelineBuilder::Build(RenderPipeline& pipeline, HiZOcclusionSystem* hiZOcclusion)
    {
        // 各パスは (フェーズ, フェーズ内優先度) で登録する。
        // 実行順・バリアは各パスの DeclareResources 宣言から RenderGraph が導出する。

        // フレーム前処理: DXR 加速構造構築（frameNumber ガードでフレーム内 1 回のみ実行）
        // 布の頂点は、加速構造を作る前に書いておく
        pipeline.AddPass(std::make_unique<ClothPass>(), RenderPassPhase::FrameSetup, -10);
        pipeline.AddPass(std::make_unique<ASBuildPass>(), RenderPassPhase::FrameSetup);
#ifdef CORE_EDITOR
        // 画素デバッガが頼んだフレームだけ、レイを撃つどの効果よりも先に記録先を用意する
        pipeline.AddPass(std::make_unique<RTDebugRayRecordPass>(), RenderPassPhase::FrameSetup, 5);
#endif

        // フレーム前処理: 雨が当たる所を見分ける地図（雨を使うシーンだけ。要る区画だけ作り直す）
        pipeline.AddPass(std::make_unique<RainMapPass>(), RenderPassPhase::FrameSetup, 7);

        // フレーム前処理: 大気散乱 LUT 生成（パラメータ変更時のみ Compute 実行）
        // パス自身が SRV ヒープをバインドするため、フレーム先頭でも安全に実行できる
        pipeline.AddPass(std::make_unique<AtmosphereLUTPass>(), RenderPassPhase::FrameSetup, 10);

        // フレーム前処理: ボリューメトリック雲のノイズ生成（ダーティ時のみ Compute 実行）
        pipeline.AddPass(std::make_unique<VolumetricCloudNoisePass>(), RenderPassPhase::FrameSetup, 20);

        // 雲シャドウマップ: Deferred ライティングとゴッドレイの双方が読むので
        // ライティングより前のこのフェーズで生成する（GameView のみ）
        pipeline.AddPass(std::make_unique<CloudShadowMapPass>(), RenderPassPhase::FrameSetup, 30);

        // フレーム前処理: FFT 波面を 1 フレーム進める。コースティクス・RT 反射/屈折・水面は
        // どれもこの結果を読むので、その前に置く（コストの分類は水面）
        pipeline.AddPass(
            std::make_unique<FFTOceanPass>(), RenderPassPhase::FrameSetup, 40,
            GpuTimingCategory::Water);

        // フレーム前処理: 水の波紋の源を入れて波を進める。水面と RT の水面パスが読む
        pipeline.AddPass(
            std::make_unique<WaterRipplePass>(), RenderPassPhase::FrameSetup, 41,
            GpuTimingCategory::Water);

        // フレーム前処理: 物がかき回した所の泡と、物が起こした水の流れを進める。水面が読む
        pipeline.AddPass(
            std::make_unique<WaterObjectFoamPass>(), RenderPassPhase::FrameSetup, 43,
            GpuTimingCategory::Water);

        // フレーム前処理: 粗い格子と岸の細かい格子の頂点の変位を書く。水面の描画・RT の水面パス・水面の高さの問い合わせが読む
        pipeline.AddPass(
            std::make_unique<WaterShoreMeshDisplacementPass>(), RenderPassPhase::FrameSetup, 42,
            GpuTimingCategory::Water);

        // フレーム前処理: ゲームが聞いた点の水面の高さを、FFT 波面の計算後に評価する
        pipeline.AddPass(
            std::make_unique<WaterHeightQueryPass>(), RenderPassPhase::FrameSetup, 45,
            GpuTimingCategory::Water);

        // フレーム前処理: ライトの表と、升ごとに届くライトの格子。反射・ライティング・霧・半透明が読む
        pipeline.AddPass(std::make_unique<LightGridPass>(), RenderPassPhase::FrameSetup, 50);

        // G-Buffer 蓄積（不透明 Model / SkinnedModel の描画）
        pipeline.AddPass(std::make_unique<GBufferPass>(), RenderPassPhase::GBuffer);

        // デカール: G-Buffer の材質を書き換える（AO・影・反射・ライティングは書き換えた後を読む）
        pipeline.AddPass(std::make_unique<DecalPass>(), RenderPassPhase::GBuffer, 10);
        pipeline.AddPass(std::make_unique<RainSurfacePass>(), RenderPassPhase::GBuffer, 20);

        // G-Buffer 完成直後: Hi-Z ピラミッド構築 + 遮蔽判定（メイン GameView のみ。
        // 結果はフレームリング一巡後の Model::Draw が Submit スキップに使う）
        pipeline.AddPass(std::make_unique<HiZOcclusionPass>(hiZOcclusion), RenderPassPhase::PreLighting, 5);

        // レイトレーシングの効果のパス（RT_EFFECT_REGISTER で申告したフェーズと優先度へ入る）
        // 影は PreLighting の 10〜12、RT コースティクスは PreLighting の 20、
        // 海の範囲マップ・海底の高さ・RT 屈折・RT 反射は Water の 3・5・10・15
        RTEffectRegistry::Get().AddPasses(pipeline);

        // ライティング前処理: SSAO / コースティクス
        auto ssaoPass = std::make_unique<SSAOPass>();
        ssaoPass->SetSSAOTargetName(RenderTargetNames::SSAOBuffer);
        ssaoPass->SetSSAOBlurTargetName(RenderTargetNames::SSAOBlurBuffer);
        pipeline.AddPass(std::move(ssaoPass), RenderPassPhase::PreLighting, 0);
#ifdef CORE_EDITOR
        // レイトレーシングのデバッグ窓が頼んだフレームだけ、RT から見たシーンとレイの追跡を撃つ
        pipeline.AddPass(std::make_unique<RTDebugScenePass>(), RenderPassPhase::PreLighting, 15);
#endif
        // スクリーンスペースのコースティクスは実行順の都合で PreLighting だが、コストの分類は水面
        pipeline.AddPass(
            std::make_unique<WaterCausticsPass>(), RenderPassPhase::PreLighting, 30,
            GpuTimingCategory::Water);

        // Deferred ライティング: G-Buffer を読み取り SceneColor を生成
        pipeline.AddPass(std::make_unique<DeferredLightingPass>(), RenderPassPhase::Lighting);

        // ライティング後: 空気遠近感の合成（GameView のみ）
        pipeline.AddPass(std::make_unique<AerialPerspectivePass>(), RenderPassPhase::PostLighting, 10);

        // ボリュメトリックフォグの格子: 霧の濃さ → 散乱する光 → 手前から積み上げ。FogPass が合成する（GameView のみ）
        pipeline.AddPass(std::make_unique<VolumetricFogInjectPass>(), RenderPassPhase::PostLighting, 20);
        pipeline.AddPass(std::make_unique<VolumetricFogLightScatteringPass>(), RenderPassPhase::PostLighting, 21);
        pipeline.AddPass(std::make_unique<VolumetricFogIntegratePass>(), RenderPassPhase::PostLighting, 22);

        // Forward 合成（従来の大箱 GeometryPass をキュー単位の 3 パスへ分割）
        // 不透明 Model/SkinnedModel は投入時に GBuffer 経路へ振り分け済みなので含まれない
        pipeline.AddPass(std::make_unique<GeometryPass>(), RenderPassPhase::Sky, 0);
        pipeline.AddPass(std::make_unique<SkyBoxQueuePass>(), RenderPassPhase::Sky, 10);

        // ボリューメトリック雲: SkyBox 描画後の SceneColor へレイマーチ結果を合成（GameView のみ）
        pipeline.AddPass(std::make_unique<VolumetricCloudPass>(), RenderPassPhase::Sky, 20);

        // ゴッドレイ: 雲シャドウマップ生成 + 内散乱の遮蔽差分を SceneColor へ合成（GameView のみ）
        pipeline.AddPass(std::make_unique<GodRayPass>(), RenderPassPhase::Sky, 30);

        // 高さフォグ: 空・雲・ゴッドレイまで載った SceneColor へフォグを合成（GameView のみ）
        // 背景（穴・世界の縁）も対象にするため SkyBox 描画より後、半透明より前に置く
        pipeline.AddPass(std::make_unique<FogPass>(), RenderPassPhase::Sky, 40);

        // 水面: 背景 SceneColor の複製(0) → 深度の複製(1) → 海の範囲マップ(3) → 海底の高さ(5) → 岸の泡(7)
        //       → RT 屈折(10) → RT 反射(15) → 水面合成(20)（データフロー順。RT の 4 つは効果の申告から入る）
        // 水面は複製した深度で水の厚みを測り、自分の深度を SceneDepth へ書く
        pipeline.AddPass(std::make_unique<SceneColorCopyPass>(), RenderPassPhase::Water, 0);
        pipeline.AddPass(std::make_unique<SceneDepthCopyPass>(), RenderPassPhase::Water, 1);
        pipeline.AddPass(std::make_unique<WaterShoreFoamPass>(), RenderPassPhase::Water, 7);
        pipeline.AddPass(std::make_unique<WaterSurfacePass>(), RenderPassPhase::Water, 20);

        // 半透明（パーティクル・ブレンドするモデル・スプライト）は水面の後に重ねる。
        // 水面より奥の部分は水面が書いた深度で隠れる。
        // 半透明が画面の色を読むフレームは、その前に水面まで載った色を写し直す
        pipeline.AddPass(std::make_unique<TransparentSceneColorCopyPass>(), RenderPassPhase::Transparent, -10);
        pipeline.AddPass(std::make_unique<TransparentQueuePass>(), RenderPassPhase::Transparent, 0);
        // 雨粒と水はね（雨が降っているシーンだけ）
        pipeline.AddPass(std::make_unique<RainDropPass>(), RenderPassPhase::Transparent, 5);
        // ラインは水面と半透明の後に重ねる
        pipeline.AddPass(std::make_unique<LineQueuePass>(), RenderPassPhase::Transparent, 10);

        // TAA: トーンマップ前の HDR 空間で解決する（ポストエフェクト列より必ず前）
        pipeline.AddPass(std::make_unique<TAAPass>(), RenderPassPhase::PostProcess, 0);

        // 超解像の材料: 画素ごとの動き（前の絵を重ねる方式だけ）
        pipeline.AddPass(std::make_unique<UpscaleMotionPass>(), RenderPassPhase::PostProcess, 1);

        // 超解像: 小さく描いた絵を画面の大きさへ直す。ここから後ろは画面の大きさで動く
        pipeline.AddPass(std::make_unique<UpscalePass>(), RenderPassPhase::PostProcess, 3);

        // CAS: TAA でぼけた分のシャープ化。必ず TAA・超解像の直後
        pipeline.AddPass(std::make_unique<CASPass>(), RenderPassPhase::PostProcess, 5);

        // ポストエフェクト（有効エフェクト列は Graph 構築時にノード分解される）
        pipeline.AddPass(std::make_unique<PostEffectPass>(), RenderPassPhase::PostProcess, 10);
#ifdef CORE_EDITOR
        // レイトレーシングのデバッグ窓が見ている中間結果に色を付ける（全部の効果の後）
        pipeline.AddPass(std::make_unique<RTDebugVisualizePass>(), RenderPassPhase::PostProcess, 20);
#endif

        // バックバッファへの最終出力
        auto backBufferPass = std::make_unique<BackBufferPass>();
        backBufferPass->SetRenderTargetName(RenderTargetNames::BackBuffer);  // 名前ベースで指定
        pipeline.AddPass(std::move(backBufferPass), RenderPassPhase::Final);
    }
}
