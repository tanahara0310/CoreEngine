#include "pch.h"
#include "BaseModelRenderer.h"
#include "Camera/Camera.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/Material/MaterialConstants.h"
#include "Graphics/Material/SurfaceMaterialPipeline.h"
#include "Graphics/Model/TransformationMatrix.h"
#include "Graphics/Shader/ShaderReflectionData.h"
#include "Graphics/Pipeline/CustomShaderPipeline.h"
#include "Graphics/Pipeline/GraphicsPipelineUtil.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/Render/GBuffer/GBufferManager.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Render/Model/Instancing/InstanceBatchManager.h"
#include "Graphics/Render/RenderTarget/SceneColorRead.h"
#include "Graphics/Render/RenderTarget/SceneDepth.h"
#include "Diagnostics/EngineStats.h"
#include "Utility/Logger/Logger.h"

#include <stdexcept>
#include <utility>
#include <vector>

namespace CoreEngine
{
    BaseModelRenderer::BaseModelRenderer() = default;
    BaseModelRenderer::~BaseModelRenderer() = default;

    const SurfaceMaterialVariant* BaseModelRenderer::GetRayReflectionVariant(bool skinned)
    {
        if (rayReflectionCBV_ == 0 || rayReflectionHitShadingCBV_ == 0 || !rayReflectionPipeline_) {
            return nullptr;
        }
        return rayReflectionPipeline_->GetVariant(SurfaceMaterialPipeline::Pass::Forward, skinned);
    }

    void BaseModelRenderer::BuildPipelines(ID3D12Device* device, const PipelineDesc& desc)
    {
        shaderCompiler_->Initialize();
        reflectionBuilder_->Initialize(shaderCompiler_->GetDxcUtils());

        // シェーダーをコンパイルし、リフレクションを構築（RootSignature 自動生成に使用）
        const std::string name = desc.name;
        const auto forwardShaders = GraphicsPipelineUtil::CompileShaders(*shaderCompiler_, *reflectionBuilder_,
            desc.forwardVS, desc.forwardPS, name, forwardReflectionData_);
        const auto gBufferShaders = GraphicsPipelineUtil::CompileShaders(*shaderCompiler_, *reflectionBuilder_,
            desc.gBufferVS, desc.gBufferPS, name + "_GBuffer", gBufferReflectionData_);

        // RootSignature 構成: CBV は高速な Root Descriptor、SRV は Descriptor Table
        // ただし通常モデルの gInstanceData は Root Descriptor（インスタンシング用バッファは頻繁に変わるため）
        RootSignatureConfig config;
        config.SetDefaultCBVStrategy(BindingStrategy::RootDescriptor);
        config.SetDefaultSRVStrategy(BindingStrategy::DescriptorTable);
        if (!desc.skinned) {
            config.ConfigureResource("gInstanceData", BindingStrategy::RootDescriptor); // インスタンスデータは Root SRV
        }
        config.ConfigureSampler("gShadowSampler", SamplerConfig::Shadow());
        config.ConfigureSampler("gSampler", SamplerConfig::Anisotropic());
        config.ConfigureSampler("gClampSampler", SamplerConfig::LinearClamp());
        // 頂点アニメーションの時間・風はパスごとに差す 8 個の 32bit 値なのでルート定数にする
        config.ConfigureResource("gVertexAnim", BindingStrategy::RootConstants);

        const std::string errorLabel = desc.errorLabel;
        GraphicsPipelineUtil::BuildRootSignature(
            *forwardRootSignatureMg_, device, *forwardReflectionData_, config, errorLabel);
        GraphicsPipelineUtil::BuildRootSignature(*gBufferRootSignatureMg_, device, *gBufferReflectionData_, config,
            errorLabel.empty() ? std::string("GBuffer") : errorLabel + " GBuffer");

        // CBV サイズ検証: C++ 構造体と HLSL 構造体のレイアウトが一致しているか確認
        std::vector<std::pair<std::string, size_t>> cbvSizes;
        if (desc.skinned) {
            cbvSizes.emplace_back("gTransformationMatrix", sizeof(TransformationMatrix));
        }
        cbvSizes.emplace_back("gMaterial", sizeof(MaterialConstants));
        forwardReflectionData_->ValidateAllCBVSizes(cbvSizes);
        gBufferReflectionData_->ValidateAllCBVSizes(cbvSizes);

        // 必須リソースの存在確認は宣言表で行う。表のすべてが照合され、種別違いも検出される
        ResolveBindings(desc.forwardDecls, desc.gBufferDecls, ModelBind::Slot::Count, name);

        // フォワードパス PSO: 全ブレンドモード分を事前生成
        const std::string debugPrefix = desc.debugPrefix;
        const auto configureForward = [&](PipelineStateBuilder& builder) {
            builder.SetDebugName(debugPrefix + "Forward")
                .SetInputLayoutFromReflection(*forwardReflectionData_)
                .SetRasterizer(D3D12_CULL_MODE_BACK, D3D12_FILL_MODE_SOLID)
                .SetDepthStencil(true, true)
                .SetPrimitiveTopology(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
        };
        PipelineStateBuilder forwardBuilder = forwardPsoMg_->CreateBuilder();
        configureForward(forwardBuilder);
        bool result = forwardBuilder.BuildAllBlendModes(device, forwardShaders.vs.Get(), forwardShaders.ps.Get(),
            forwardRootSignatureMg_->GetRootSignature());

        // GBuffer パス PSO: マルチレンダーターゲットフォーマットを指定して生成
        const auto configureGBuffer = [&](PipelineStateBuilder& builder) {
            builder.SetDebugName(debugPrefix + "GBuffer")
                .SetInputLayoutFromReflection(*gBufferReflectionData_)
                .SetRasterizer(D3D12_CULL_MODE_BACK, D3D12_FILL_MODE_SOLID)
                .SetDepthStencil(true, true)
                .SetPrimitiveTopology(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE)
                .SetRenderTargetFormats(GBufferManager::kRenderTargetFormats, static_cast<UINT>(std::size(GBufferManager::kRenderTargetFormats)));
        };
        PipelineStateBuilder gBufferBuilder = gBufferPsoMg_->CreateBuilder();
        configureGBuffer(gBufferBuilder);
        bool gBufferResult = gBufferBuilder.BuildGBuffer(device, gBufferShaders.vs.Get(), gBufferShaders.ps.Get(),
            gBufferRootSignatureMg_->GetRootSignature());

        if (!result || !gBufferResult) {
            const std::string label = errorLabel.empty() ? std::string() : errorLabel + " ";
            throw std::runtime_error("Failed to create " + label + "Pipeline State Object");
        }

        // 裏の面も描く PSO は、両面の材質を初めて描くときに組む
        forwardTwoSidedPsos_.Prepare(device, forwardShaders.vs, forwardShaders.ps,
            forwardRootSignatureMg_->GetRootSignature(), debugPrefix + "Forward", configureForward);
        gBufferTwoSidedPsos_.Prepare(device, gBufferShaders.vs, gBufferShaders.ps,
            gBufferRootSignatureMg_->GetRootSignature(), debugPrefix + "GBuffer", configureGBuffer);

        // 初期状態として BlendModeNone の PSO を保持
        forwardPipelineState_ = forwardPsoMg_->GetPipelineState(BlendMode::kBlendModeNone);
        gBufferPipelineState_ = gBufferPsoMg_->GetPipelineState(BlendMode::kBlendModeNone);

        // シェーダーのコンパイルと PSO の組み立ては、初めて使うときに行う
        rayReflectionPipeline_ = std::make_unique<SurfaceMaterialPipeline>(
            device, *shaderCompiler_, *reflectionBuilder_, kRayReflectionSurfaceShader, SurfacePixelProfile::RayTracing);
    }

    void BaseModelRenderer::ResolveBindings(
        const ShaderBindingDecl* forwardDecls,
        const ShaderBindingDecl* gBufferDecls,
        size_t count,
        const std::string& debugName)
    {
        assert(forwardReflectionData_ && gBufferReflectionData_ && "RootSignature 構築後に呼ぶこと");

        // 宣言表とシェーダー実体を突き合わせる（改名・削除・種別違いはここで throw される）
        forwardBindings_ = BindingTable::Resolve(
            *forwardReflectionData_, forwardDecls, count, debugName);
        gBufferBindings_ = BindingTable::Resolve(
            *gBufferReflectionData_, gBufferDecls, count, debugName + "_GBuffer");
    }

    void BaseModelRenderer::BindModelDrawPacket(
        ID3D12GraphicsCommandList* cmdList, const ModelDrawPacket& packet,
        const CustomShaderPipeline* customPipeline)
    {
        // カスタム RootSignature 使用時はそのシェーダー側のスロットを使う
        const BindingTable& table = customPipeline
            ? customPipeline->GetModelBindings()
            : (isInGBufferPass_ ? gBufferBindings_ : forwardBindings_);
        BindModelDrawPacket(cmdList, packet, table);
    }

    void BaseModelRenderer::BindModelDrawPacket(
        ID3D12GraphicsCommandList* cmdList, const ModelDrawPacket& packet,
        const BindingTable& table)
    {
        BindModelDrawResources(cmdList, packet, table);
        cmdList->DrawIndexedInstanced(packet.indexCount, packet.instanceCount, packet.startIndex, 0, 0);

        // 統計情報を記録（インスタンシング判定 + 三角形数集計）
        const bool isInstanced = packet.instanceCount > 1;
        EngineStats::GetInstance().RecordDrawCall(
            isInstanced, packet.instanceCount, packet.indexCount, /*vertexCountPerInstance=*/0);
    }

    void BaseModelRenderer::BindModelDrawResources(
        ID3D12GraphicsCommandList* cmdList, const ModelDrawPacket& packet,
        const BindingTable& table)
    {
        cmdList->IASetVertexBuffers(0, packet.vertexBufferViewCount, packet.vertexBufferViews.data());
        cmdList->IASetIndexBuffer(&packet.indexBufferView);

        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Graphics);
        auto slotOf = [&table](ModelBind::Slot slot) -> RootSlot { return table[slot]; };

        // インスタンシング: 通常モデルは Root SRV、スキニングモデルは従来 CBV を使用
        // どちらを呼ぶかは RootSlot の種別から ShaderBinder が決める
        if (packet.instanceDataSRV != 0) {
            binder.Set(slotOf(packet.isSkinned ? ModelBind::gTransformationMatrix
                                               : ModelBind::gInstanceData),
                       packet.instanceDataSRV);
        }
        if (packet.materialCBV != 0) {
            binder.Set(slotOf(ModelBind::gMaterial), packet.materialCBV);
        }
        if (packet.baseColorSRV.ptr != 0) {
            binder.Set(slotOf(ModelBind::gTexture), packet.baseColorSRV);
        }
        if (packet.normalMapSRV.ptr != 0) {
            binder.Set(slotOf(ModelBind::gNormalMap), packet.normalMapSRV);
        }
        if (packet.metallicRoughnessSRV.ptr != 0) {
            binder.Set(slotOf(ModelBind::gMetallicRoughnessMap), packet.metallicRoughnessSRV);
        }
        if (packet.emissiveSRV.ptr != 0) {
            binder.Set(slotOf(ModelBind::gEmissiveMap), packet.emissiveSRV);
        }
        if (packet.occlusionSRV.ptr != 0) {
            binder.Set(slotOf(ModelBind::gAOMap), packet.occlusionSRV);
        }
        if (packet.isSkinned && packet.prevSkinnedPositionSRV.ptr != 0) {
            binder.Set(slotOf(ModelBind::gPrevSkinnedPositions), packet.prevSkinnedPositionSRV);
        }
        if (packet.vertexColorSRV.ptr != 0) {
            binder.Set(slotOf(ModelBind::gVertexColors), packet.vertexColorSRV);
        }
    }

    void BaseModelRenderer::SetTwoSided(ID3D12GraphicsCommandList* cmdList, bool twoSided)
    {
        ID3D12PipelineState* pipelineState = nullptr;
        if (twoSided) {
            pipelineState = isInGBufferPass_ ? gBufferTwoSidedPsos_.Get(BlendMode::kBlendModeNone)
                                             : forwardTwoSidedPsos_.Get(currentBlendMode_);
        }
        cmdList->SetPipelineState(pipelineState ? pipelineState : GetCurrentPipelineState());
    }

    void BaseModelRenderer::RestoreDefaultPSO(ID3D12GraphicsCommandList* cmdList)
    {
        // カスタムシェーダーが独自 RootSignature を使用した場合に備えて RS も既定に戻す
        cmdList->SetGraphicsRootSignature(forwardRootSignatureMg_->GetRootSignature());
        cmdList->SetPipelineState(forwardPipelineState_);

        // 標準 RS に戻したので、BeginPass で設定したシーンリソースを再バインドする
        // （SetGraphicsRootSignature を呼ぶと全バインドがリセットされるため）
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Graphics);
        BindForwardSceneResources(binder, forwardBindings_);
    }

    void BaseModelRenderer::BindPassSceneResources(ID3D12GraphicsCommandList* cmdList, const BindingTable& bindings)
    {
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Graphics);
        BindForwardSceneResources(binder, bindings);
    }

    void BaseModelRenderer::RestorePassPipeline(ID3D12GraphicsCommandList* cmdList)
    {
        if (!isInGBufferPass_) {
            RestoreDefaultPSO(cmdList);
            return;
        }
        cmdList->SetGraphicsRootSignature(gBufferRootSignatureMg_->GetRootSignature());
        cmdList->SetPipelineState(gBufferPipelineState_);
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Graphics);
        BindVertexAnimation(binder, gBufferBindings_);
    }

    void BaseModelRenderer::BindForwardSceneResources(
        ShaderBinder& binder, const BindingTable& table)
    {
        if (cameraCBV_ != 0) {
            binder.Set(table[ModelBind::gCamera], cameraCBV_);
        }
        if (lightManager_) {
            lightManager_->SetLightsToCommandList(
                binder,
                table[ModelBind::gLightCounts],
                table[ModelBind::gDirectionalLights],
                table[ModelBind::gLocalLights],
                table[ModelBind::gLightGridList],
                table[ModelBind::gLightGridCells],
                table[ModelBind::gLightProfiles],
                table[ModelBind::gLightShadowVolume]);
        }
        if (rtShadowMaskHandle_.ptr != 0) {
            binder.Set(table[ModelBind::gRTShadowMask], rtShadowMaskHandle_);
        }
        // 空の環境光（SH とキューブマップは、有効なフレームだけシェーダが読む）
        if (skyAmbientCBV_ != 0) {
            binder.Set(table[ModelBind::gSkyAmbient], skyAmbientCBV_);
        }
        if (skyIrradianceSHHandle_.ptr != 0) {
            binder.Set(table[ModelBind::gSkyIrradianceSH], skyIrradianceSHHandle_);
        }
        if (skySpecularMapHandle_.ptr != 0) {
            binder.Set(table[ModelBind::gSkySpecularMap], skySpecularMapHandle_);
        }
        // 動く光の照り返し（画像は点を測り終えたフレームだけ。ほかのフレームは入れ物の段の数 0 で読まない）
        if (ddgiVolumeCBV_ != 0) {
            binder.Set(table[ModelBind::gDDGIVolume], ddgiVolumeCBV_);
        }
        if (ddgiIrradianceHandle_.ptr != 0 && ddgiDistanceHandle_.ptr != 0 && ddgiProbeDataHandle_.ptr != 0) {
            binder.Set(table[ModelBind::gDDGIIrradiance], ddgiIrradianceHandle_);
            binder.Set(table[ModelBind::gDDGIDistance], ddgiDistanceHandle_);
            binder.Set(table[ModelBind::gDDGIProbeData], ddgiProbeDataHandle_);
        }
        // 半透明の物が自分で撃つレイ（まわりの物を映す組だけが読む）
        if (rayReflectionCBV_ != 0 && rayReflectionHitShadingCBV_ != 0) {
            binder.Set(table[ModelBind::gForwardReflection], rayReflectionCBV_);
            binder.Set(table[ModelBind::RTHitShadingConstants], rayReflectionHitShadingCBV_);
        }
        // フォグはブレンドモードで差すバリアントを選ぶ。
        // 不透明フォワードは全画面パス（FogPass）が深度から掛けるので、ここで掛けると二重になる。
        // 加算・スクリーンは内散乱を足すと、背後の不透明面に既に乗った分と二重に光る
        if (const D3D12_GPU_VIRTUAL_ADDRESS fogCBV = SelectFogConstants(); fogCBV != 0) {
            binder.Set(table[ModelBind::gFog], fogCBV);
        }
        // ボリュメトリックの格子（定数が格子を使うビューだけ。G-Buffer は霧を掛けない）
        if (!isInGBufferPass_ && fogVolumetric_.IsValid()) {
            binder.Set(table[ModelBind::gVolumetricFogIntegrated], fogVolumetric_.integratedSrv);
            binder.Set(table[ModelBind::gVolumetricFogFarLight], fogVolumetric_.farLightSrv);
            binder.Set(table[ModelBind::gVolumetricFogFarMedia], fogVolumetric_.farMediaCbv);
        }
        // 画面の深度は、半透明には写しを、GBuffer には「奥に何も無い」テクスチャを差す
        if (sceneDepth_) {
            if (const RootSlot depthSlot = table[ModelBind::gSceneDepthTexture]; depthSlot.IsValid()) {
                binder.Set(depthSlot,
                    isInGBufferPass_ ? sceneDepth_->GetFarTextureSRV() : sceneDepth_->AcquireTransparentReadSRV());
            }
            if (const D3D12_GPU_VIRTUAL_ADDRESS params = sceneDepth_->GetShaderParams(); params != 0) {
                binder.Set(table[ModelBind::gSceneDepthParams], params);
            }
        }
        // 画面の色は、半透明には写しを、GBuffer と合成なしには代わりのテクスチャを差す
        if (sceneColor_) {
            if (const RootSlot colorSlot = table[ModelBind::gSceneColorTexture]; colorSlot.IsValid()) {
                const bool readable = !isInGBufferPass_ && currentBlendMode_ != BlendMode::kBlendModeNone;
                binder.Set(colorSlot, readable ? sceneColor_->AcquireTransparentReadSRV() : sceneColor_->GetFallbackSRV());
            }
        }
        // RS を差し替えるとルート定数も消えるので、シーンリソースと一緒に差し直す
        BindVertexAnimation(binder, table);
    }

    void BaseModelRenderer::BindVertexAnimation(ShaderBinder& binder, const BindingTable& table) const
    {
        binder.SetConstants(table[ModelBind::gVertexAnim], vertexAnimParams_);
    }

    D3D12_GPU_VIRTUAL_ADDRESS BaseModelRenderer::SelectFogConstants() const
    {
        switch (currentBlendMode_) {
        case BlendMode::kBlendModeNone:   return fogDisabledCBV_;
        case BlendMode::kBlendModeAdd:
        case BlendMode::kBlendModeScreen: return fogAdditiveCBV_;
        default:                          return fogFullCBV_;
        }
    }

    void BaseModelRenderer::BindSceneResourcesWithCustomPipeline(
        ID3D12GraphicsCommandList* cmdList,
        const CustomShaderPipeline* customPipeline)
    {
        if (!customPipeline) {
            return;
        }

        // カスタムシェーダー側の解決済み表でシーンレベルのリソースを再バインドする
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Graphics);
        BindForwardSceneResources(binder, customPipeline->GetModelBindings());
    }

    void BaseModelRenderer::BeginPass(ID3D12GraphicsCommandList* cmdList, BlendMode blendMode) {
        currentCommandList_ = cmdList;
        isInGBufferPass_ = false;
        vertexAnimParams_ = VertexAnimationParams::Build();

        if (blendMode != currentBlendMode_) {
            currentBlendMode_ = blendMode;
            forwardPipelineState_ = forwardPsoMg_->GetPipelineState(blendMode);
        }

        BindPassPipeline(cmdList, forwardRootSignatureMg_->GetRootSignature(), forwardPipelineState_);

        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Graphics);
        BindForwardSceneResources(binder, forwardBindings_);
    }
    void BaseModelRenderer::BeginGBufferPass(ID3D12GraphicsCommandList* cmdList) {
        currentCommandList_ = cmdList;
        // GBuffer パス中であることを記録
        isInGBufferPass_ = true;

        // GBuffer 用 RootSignature・PSO・プリミティブトポロジーを設定
        BindPassPipeline(cmdList, gBufferRootSignatureMg_->GetRootSignature(), gBufferPipelineState_);

        // 頂点アニメーション（植物の揺れ・魚の泳ぎ）の時間・風。GBuffer の VS も Object3dVertex.hlsli を使う
        vertexAnimParams_ = VertexAnimationParams::Build();
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Graphics);
        BindVertexAnimation(binder, gBufferBindings_);

        // gTexture の存在検証は起動時の契約照合（kGBuffer で Required 宣言）が行う
    }

    void BaseModelRenderer::EndPass() {
        // インスタンシングバッチをフラッシュ（溜まった描画を実行）
        if (instanceBatchManager_ && currentCommandList_) {
            instanceBatchManager_->Flush(currentCommandList_, this, isInGBufferPass_);
        }

        // パス終了時に GBuffer フラグをリセット
        isInGBufferPass_ = false;
        currentCommandList_ = nullptr;
    }

    void BaseModelRenderer::SetCamera(const Camera* camera) {
        // カメラが有効な場合は GPU 仮想アドレスを保持し、無効時は 0 にリセット
        cameraCBV_ = camera ? camera->GetGPUVirtualAddress() : 0;
    }
}
