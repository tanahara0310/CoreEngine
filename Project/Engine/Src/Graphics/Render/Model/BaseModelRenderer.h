#pragma once
#include "Graphics/Fog/FogVolumetricResources.h"
#include "Graphics/Render/IRenderer.h"
#include "Graphics/Render/IGBufferRenderer.h"
#include "Graphics/Render/Model/ModelDrawPacket.h"
#include "Graphics/Pipeline/PipelineStateManager.h"
#include "Graphics/Pipeline/TwoSidedPipelineStates.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/Shader/ShaderCompiler.h"
#include "Graphics/Shader/ShaderReflectionBuilder.h"
#include "Graphics/Shader/ShaderBindingContract.h"
#include "Graphics/Render/Model/ModelBindings.h"
#include "Graphics/Render/Model/VertexAnimation.h"
#include "Math/Vector/Vector3.h"
#include <d3d12.h>
#include <wrl.h>
#include <memory>
#include <string>

namespace CoreEngine {
    class LightManager;
    class ShaderReflectionData;
    class InstanceBatchManager;
    class CustomShaderPipeline;
    class ShaderBinder;
    class SceneDepth;
    class SceneColorRead;
    class SurfaceMaterialPipeline;
    struct SurfaceMaterialVariant;
}

namespace CoreEngine
{
    /// @brief ModelRenderer / SkinnedModelRenderer 共通基底クラス
    class BaseModelRenderer : public IRenderer, public IGBufferRenderer {
    public:
        BaseModelRenderer();
        ~BaseModelRenderer() override;

        /// @brief フォワードパスを開始（RootSignature・PSO・シーン定数をバインド）
        void BeginPass(ID3D12GraphicsCommandList* cmdList, BlendMode blendMode) override;
        /// @brief GBuffer パスを開始（GBuffer 用 RootSignature・PSO をバインド）
        void BeginGBufferPass(ID3D12GraphicsCommandList* cmdList) override; // IGBufferRenderer
        /// @brief パスを終了（GBuffer フラグをリセット）
        void EndPass() override;
        /// @brief カメラの GPU 仮想アドレスを取得して保持
        void SetCamera(const Camera* camera) override;

        /// @brief フォワードパス用 RootSignature を取得
        ID3D12RootSignature* GetRootSignature() const { return forwardRootSignatureMg_->GetRootSignature(); }
        /// @brief GBuffer パス用 RootSignature を取得
        ID3D12RootSignature* GetGBufferRootSignature() const { return gBufferRootSignatureMg_->GetRootSignature(); }

        /// @brief 現在のパス（Forward/GBuffer）に応じたPSOを取得
        /// @note GPUスキニング(CS)Dispatch後にPSOを復元するために使用する
        ID3D12PipelineState* GetCurrentPipelineState() const {
            return isInGBufferPass_ ? gBufferPipelineState_ : forwardPipelineState_;
        }

        /// @brief 今のパス（前方描画か GBuffer）の既定の PSO を、裏の面も描くものか片面のものに替える
        /// @note ルートシグネチャは同じなので、差したリソースはそのまま使える
        void SetTwoSided(ID3D12GraphicsCommandList* cmdList, bool twoSided);

        /// @brief ライトマネージャーを設定
        void SetLightManager(LightManager* lightManager) { lightManager_ = lightManager; }

        /// @brief 画面の深度を設定（シェーダーグラフの Scene Depth を読むマテリアルに差す）
        void SetSceneDepth(SceneDepth* sceneDepth) { sceneDepth_ = sceneDepth; }

        /// @brief 画面の色を設定（シェーダーグラフの Scene Color を読むマテリアルに差す）
        void SetSceneColor(SceneColorRead* sceneColor) { sceneColor_ = sceneColor; }

    protected:
        /// @brief 現在のブレンドモードに応じたフォグ定数を選ぶ
        D3D12_GPU_VIRTUAL_ADDRESS SelectFogConstants() const;

    public:

        /// @brief フォワード受影用 RT シャドウマスク SRV を設定（gRTShadowMask t6）
        /// @details 毎フレーム DeferredLightingPass::Setup がメインライトのマスクを供給する。
        ///          マスク未提供フレームは white1x1（=影なし）が入る。
        void SetRTShadowMask(D3D12_GPU_DESCRIPTOR_HANDLE handle) { rtShadowMaskHandle_ = handle; }

        /// @brief 前方描画の空の環境光を設定（gSkyAmbient・gSkyIrradianceSH・gSkySpecularMap）
        /// @details 毎フレーム DeferredLightingPass::Setup が DeferredLighting と同じ値を供給する。0 のものは差さない
        void SetSkyAmbient(D3D12_GPU_VIRTUAL_ADDRESS params,
                           D3D12_GPU_DESCRIPTOR_HANDLE irradianceSH,
                           D3D12_GPU_DESCRIPTOR_HANDLE specularMap)
        {
            skyAmbientCBV_ = params;
            skyIrradianceSHHandle_ = irradianceSH;
            skySpecularMapHandle_ = specularMap;
        }

        /// @brief 前方描画の動く光の照り返しを設定（gDDGIVolume・gDDGIIrradiance・gDDGIDistance・gDDGIProbeData）
        /// @details 毎フレーム DeferredLightingPass::Setup が供給する。入れ物の段の数が 0 のフレームは画像を渡さない（0 は差さない）
        void SetDDGI(D3D12_GPU_VIRTUAL_ADDRESS volume,
                     D3D12_GPU_DESCRIPTOR_HANDLE irradiance,
                     D3D12_GPU_DESCRIPTOR_HANDLE distance,
                     D3D12_GPU_DESCRIPTOR_HANDLE probeData)
        {
            ddgiVolumeCBV_ = volume;
            ddgiIrradianceHandle_ = irradiance;
            ddgiDistanceHandle_ = distance;
            ddgiProbeDataHandle_ = probeData;
        }

        /// @brief 半透明の物が自分で撃つレイの設定（gForwardReflection）と、当たった面を照らす値（RTHitShadingConstants）を設定
        /// @details 毎フレーム DeferredLightingPass::Setup が供給する。レイを撃てないフレームは両方 0
        void SetRayReflection(D3D12_GPU_VIRTUAL_ADDRESS constants, D3D12_GPU_VIRTUAL_ADDRESS hitShading)
        {
            rayReflectionCBV_ = constants;
            rayReflectionHitShadingCBV_ = hitShading;
        }

        /// @brief まわりの物を映す前方描画の組を引く（初めてなら組む）
        /// @return レイを撃てないフレームか、組めなければ nullptr（既定のシェーダーで描く）
        const SurfaceMaterialVariant* GetRayReflectionVariant(bool skinned);

        /// @brief 今フレームのフォグ定数とボリュメトリックの格子を受け取る（gFog b7・space6）
        /// @details FogPass が毎フレーム供給する。どれを差すかはブレンドモードで決まる
        ///          （不透明は全画面パスが掛けるので恒等、加算・スクリーンは減衰のみ）。
        ///          格子は定数が格子を使うビューだけ有効（そうでなければ両方 0 で差さない）。
        void SetFogConstants(D3D12_GPU_VIRTUAL_ADDRESS full,
                             D3D12_GPU_VIRTUAL_ADDRESS additive,
                             D3D12_GPU_VIRTUAL_ADDRESS disabled,
                             const FogVolumetricResources& volumetric)
        {
            fogFullCBV_ = full;
            fogAdditiveCBV_ = additive;
            fogDisabledCBV_ = disabled;
            fogVolumetric_ = volumetric;
        }

        /// @brief モデル描画パケットをバインドして描画コマンドを発行する
        /// Model が組み立てた ModelDrawPacket を受け取り、現在のパス（Forward/GBuffer）に
        /// 応じたルートパラメータへのバインドと DrawIndexedInstanced の呼び出しを行う。
        /// @param customPipeline カスタムシェーダーパイプライン（nullptr の場合は標準インデックスを使用）
        void BindModelDrawPacket(ID3D12GraphicsCommandList* cmdList, const ModelDrawPacket& packet,
            const CustomShaderPipeline* customPipeline = nullptr);

        /// @brief 解決済みの表でモデル描画パケットをバインドして描画する（差し替えたルートシグネチャ用）
        void BindModelDrawPacket(ID3D12GraphicsCommandList* cmdList, const ModelDrawPacket& packet,
            const BindingTable& bindings);

        /// @brief 解決済みの表へモデル描画パケットの頂点・索引・行列・材質・画像を差す（描画はしない）
        /// @note 行列（instanceDataSRV）が 0 なら差さない（間接描画の引数で差すとき）
        void BindModelDrawResources(ID3D12GraphicsCommandList* cmdList, const ModelDrawPacket& packet,
            const BindingTable& bindings);

        /// @brief G バッファの段の既定のルートシグネチャでの結線の表
        const BindingTable& GetGBufferBindings() const { return gBufferBindings_; }

        /// @brief 差し替えたルートシグネチャへ、シーンのリソース（カメラ・ライト・フォグ・頂点アニメーション・画面の深度）を差し直す
        /// @note 表に無いリソースは差さない
        void BindPassSceneResources(ID3D12GraphicsCommandList* cmdList, const BindingTable& bindings);

        /// @brief 今のパス（前方描画か GBuffer）の既定のルートシグネチャと PSO へ戻し、シーンのリソースを差し直す
        void RestorePassPipeline(ID3D12GraphicsCommandList* cmdList);

        /// @brief 今の前方描画のブレンドモード
        BlendMode GetCurrentBlendMode() const { return currentBlendMode_; }

        /// @brief カスタム PSO 適用後に既定 PSO をコマンドリストへ再設定する
        /// InstanceBatchManager::DrawBatch() がカスタム PSO を使用した後に呼び出す。
        void RestoreDefaultPSO(ID3D12GraphicsCommandList* cmdList);

        /// @brief カスタム RootSignature 切り替え後にシーンレベルのリソースを再バインドする
        /// D3D12 は SetGraphicsRootSignature を呼ぶと全バインドが無効になるため、
        /// カスタム RS のインデックスでカメラ・ライト等を再設定する。
        void BindSceneResourcesWithCustomPipeline(
            ID3D12GraphicsCommandList* cmdList,
            const CustomShaderPipeline* customPipeline);

        /// @brief インスタンシングバッチマネージャーを設定（ModelManager から注入）
        void SetInstanceBatchManager(InstanceBatchManager* manager) { instanceBatchManager_ = manager; }

        /// @brief ShaderCompiler を取得（CustomShaderPipeline 構築用）
        ShaderCompiler* GetShaderCompiler() { return shaderCompiler_.get(); }

        /// @brief ShaderReflectionBuilder を取得（CustomShaderPipeline 構築用）
        ShaderReflectionBuilder* GetReflectionBuilder() { return reflectionBuilder_.get(); }

    protected:
        std::unique_ptr<RootSignatureManager> forwardRootSignatureMg_ = std::make_unique<RootSignatureManager>();
        std::unique_ptr<RootSignatureManager> gBufferRootSignatureMg_ = std::make_unique<RootSignatureManager>();
        std::unique_ptr<PipelineStateManager> forwardPsoMg_ = std::make_unique<PipelineStateManager>();
        std::unique_ptr<PipelineStateManager> gBufferPsoMg_ = std::make_unique<PipelineStateManager>();
        TwoSidedPipelineStates forwardTwoSidedPsos_; ///< 裏の面も描く前方描画の PSO
        TwoSidedPipelineStates gBufferTwoSidedPsos_; ///< 裏の面も描く GBuffer の PSO
        std::unique_ptr<ShaderCompiler>        shaderCompiler_ = std::make_unique<ShaderCompiler>();
        std::unique_ptr<ShaderReflectionBuilder> reflectionBuilder_ = std::make_unique<ShaderReflectionBuilder>();

        ID3D12PipelineState* forwardPipelineState_ = nullptr;
        ID3D12PipelineState* gBufferPipelineState_ = nullptr;
        BlendMode currentBlendMode_ = BlendMode::kBlendModeNone;
        D3D12_GPU_VIRTUAL_ADDRESS cameraCBV_ = 0;

        LightManager* lightManager_ = nullptr;
        SceneDepth* sceneDepth_ = nullptr;
        SceneColorRead* sceneColor_ = nullptr;

        D3D12_GPU_DESCRIPTOR_HANDLE rtShadowMaskHandle_ = {};

        // 今フレームの空の環境光（DeferredLightingPass が供給。0 = 未供給で差さない）
        D3D12_GPU_VIRTUAL_ADDRESS skyAmbientCBV_ = 0;
        D3D12_GPU_DESCRIPTOR_HANDLE skyIrradianceSHHandle_ = {};
        D3D12_GPU_DESCRIPTOR_HANDLE skySpecularMapHandle_ = {};

        // 今フレームの動く光の照り返し（DeferredLightingPass が供給。0 = 未供給で差さない）
        D3D12_GPU_VIRTUAL_ADDRESS ddgiVolumeCBV_ = 0;
        D3D12_GPU_DESCRIPTOR_HANDLE ddgiIrradianceHandle_ = {};
        D3D12_GPU_DESCRIPTOR_HANDLE ddgiDistanceHandle_ = {};
        D3D12_GPU_DESCRIPTOR_HANDLE ddgiProbeDataHandle_ = {};

        // 半透明の物が自分で撃つレイの定数（DeferredLightingPass が供給。0 = 撃たない）
        D3D12_GPU_VIRTUAL_ADDRESS rayReflectionCBV_ = 0;
        D3D12_GPU_VIRTUAL_ADDRESS rayReflectionHitShadingCBV_ = 0;
        std::unique_ptr<SurfaceMaterialPipeline> rayReflectionPipeline_; ///< まわりの物を映す前方描画の組

        // 今フレームのフォグ定数（FogPass が供給。0 = 未供給で差さない）
        D3D12_GPU_VIRTUAL_ADDRESS fogFullCBV_ = 0;
        D3D12_GPU_VIRTUAL_ADDRESS fogAdditiveCBV_ = 0;
        D3D12_GPU_VIRTUAL_ADDRESS fogDisabledCBV_ = 0;
        FogVolumetricResources fogVolumetric_{};

        // 頂点アニメーションの時間・風（ルート定数 gVertexAnim。パスの開始時に作り直す）
        VertexAnimationParams vertexAnimParams_{};

        // シェーダーリフレクションデータ
        std::unique_ptr<ShaderReflectionData> forwardReflectionData_;
        std::unique_ptr<ShaderReflectionData> gBufferReflectionData_;
        // 自身が最後に Begin したパス種別（PSO 復元とバッチ Flush 用の内部状態。
        // 描画側のパス判定は DrawViewInfo で明示的に渡されるため、外部へは公開しない）
        bool isInGBufferPass_ = false;

        // 解決済みルートパラメータ表（Initialize 後に一度だけ解決。添字は ModelBind::Slot）
        BindingTable forwardBindings_;
        BindingTable gBufferBindings_;

        InstanceBatchManager* instanceBatchManager_ = nullptr;
        ID3D12GraphicsCommandList* currentCommandList_ = nullptr;

        /// @brief 前方描画と G-Buffer の 2 組のパイプラインの作り方（派生ごとに違う所）
        struct PipelineDesc {
            const wchar_t* forwardVS = nullptr;   ///< 前方描画の頂点シェーダー
            const wchar_t* forwardPS = nullptr;   ///< 前方描画のピクセルシェーダー
            const wchar_t* gBufferVS = nullptr;   ///< G-Buffer の頂点シェーダー
            const wchar_t* gBufferPS = nullptr;   ///< G-Buffer のピクセルシェーダー
            const char* name = "";                ///< リフレクションと宣言表の照合の名前（G-Buffer は末尾に "_GBuffer" が付く）
            const char* debugPrefix = "";         ///< PSO のデバッグ名の頭（"<頭>Forward" と "<頭>GBuffer"）
            const char* errorLabel = "";          ///< 失敗したときの例外に入れる名前（空なら入れない）
            /// true: 変換行列を定数バッファ（gTransformationMatrix）で受け、大きさも確かめる
            /// false: インスタンスデータ（gInstanceData）をルートの SRV で受ける
            bool skinned = false;
            const ShaderBindingDecl* forwardDecls = nullptr; ///< 前方描画の宣言表
            const ShaderBindingDecl* gBufferDecls = nullptr; ///< G-Buffer の宣言表
        };

        /// @brief シェーダーのコンパイルから 2 組の RootSignature・PSO までを作り、宣言表を照合する
        /// @throws std::runtime_error RootSignature か PSO を作れなかったとき、または契約違反
        void BuildPipelines(ID3D12Device* device, const PipelineDesc& desc);

        /// @brief Initialize 完了後に一度だけ呼び、宣言表をシェーダー実体と突き合わせる
        /// @param forwardDecls  フォワードパス用の宣言表（ModelBind::kForward 等）
        /// @param gBufferDecls  G-Buffer パス用の宣言表
        /// @param debugName     ログ用の識別名
        /// @throws std::runtime_error 契約違反（必須リソースの不在・種別違い）
        /// @note 派生クラスが自分のシェーダーに合う宣言表を渡す
        void ResolveBindings(
            const ShaderBindingDecl* forwardDecls,
            const ShaderBindingDecl* gBufferDecls,
            size_t count,
            const std::string& debugName);

        /// @brief フォワードパスのシーンレベルリソース（カメラ・ライト・フォグ・頂点アニメーション）を差す
        /// @param table エンジン既定 RS の表、またはカスタムシェーダーの表
        /// @note 既定パスとカスタムパスで処理が同じなので 1 箇所に集約している
        void BindForwardSceneResources(ShaderBinder& binder, const BindingTable& table);

        /// @brief 頂点アニメーションの時間・風（ルート定数 gVertexAnim）を差す
        /// @note 宣言していないシェーダー（スキニング・カスタム）では表のスロットが無効なので何もしない
        void BindVertexAnimation(ShaderBinder& binder, const BindingTable& table) const;
    };
}
