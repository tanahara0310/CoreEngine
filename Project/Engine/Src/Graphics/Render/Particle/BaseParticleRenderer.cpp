#include "pch.h"
#include "BaseParticleRenderer.h"
#include "Particle/Emitter/CpuEmitter.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/RHI/Resource/ResourceFactory.h"
#include "Graphics/Shader/ShaderReflectionData.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Render/Particle/ParticleBindings.h"
#include "Graphics/Render/RenderTarget/SceneColorRead.h"
#include "Graphics/Render/RenderTarget/SceneDepth.h"
#include "Graphics/Render/RenderingTechnique/Lighting/DeferredLightingTechnique.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/RHI/Resource/UploadRing.h"
#include "Particle/Core/ParticleDrawSettings.h"
#include "Particle/Emitter/EmitterBase.h"
#include "Camera/Camera.h"
#include <cassert>


namespace CoreEngine
{
    void BaseParticleRenderer::Initialize(ID3D12Device* device) {
        device_ = device;


        // BaseRenderer から継承したサブシステムはすでに初期化済み

        // ルートシグネチャの作成（共通処理。シェーダーコンパイラもここで初期化される）
        CreateRootSignature();

        // パイプラインステートオブジェクトの作成（派生クラスで実装）
        CreatePSO();
    }

    void BaseParticleRenderer::BeginPass(ID3D12GraphicsCommandList* cmdList, BlendMode blendMode) {
        cmdList_ = cmdList;
        currentBlendMode_ = blendMode;

        BindPassPipeline(cmdList_, rootSignatureMg_->GetRootSignature(), psoMg_->GetPipelineState(blendMode));

        // 派生クラスでの追加処理
        OnBeginPass();
    }

    void BaseParticleRenderer::EndPass() {
        cmdList_ = nullptr;
    }

    void BaseParticleRenderer::SetCamera(const Camera* camera) {
        camera_ = camera;
    }

    void BaseParticleRenderer::SetFrameServices(GraphicsCore* graphics, SceneDepth* sceneDepth, SceneColorRead* sceneColor) {
        graphics_ = graphics;
        uploadRing_ = graphics ? &graphics->GetUploadRing() : nullptr;
        sceneDepth_ = sceneDepth;
        sceneColor_ = sceneColor;
    }

    const ParticleMaterialPipeline* BaseParticleRenderer::BeginMaterial(EmitterBase& emitter) {
        ShaderMaterialSlot& slot = emitter.GetMaterialSlot();
        if (!slot.IsSet() || !graphics_ || !uploadRing_ || !cmdList_) {
            return nullptr;
        }
        if (!slot.GetMaterial()) {
            slot.Resolve();
        }
        const ShaderMaterial* const material = slot.GetMaterial();
        const std::string shaderPath = material && !material->GetShaderPath().empty()
            ? material->GetShaderPath() : std::string(kErrorParticleShader);
        const ParticleMaterialPipeline* const pipeline = GetMaterialPipeline(shaderPath);
        ID3D12PipelineState* const pipelineState = pipeline ? pipeline->GetPipelineState(currentBlendMode_) : nullptr;
        if (!pipelineState) {
            return nullptr;
        }
        BindPassPipeline(cmdList_, pipeline->GetRootSignature(), pipelineState);
        if (!slot.BindParticle(cmdList_, *pipeline, *uploadRing_)) {
            EndMaterial();
            return nullptr;
        }
        return pipeline;
    }

    const ParticleMaterialPipeline* BaseParticleRenderer::GetMaterialPipeline(const std::string& shaderPath) {
        if (!graphics_ || !shaderCompiler_ || !reflectionBuilder_ || shaderPath.empty()) {
            return nullptr;
        }
        return materialPipelines_.Get(*graphics_, *shaderCompiler_, *reflectionBuilder_, shaderPath);
    }

    void BaseParticleRenderer::EndMaterial() {
        BindPassPipeline(cmdList_, rootSignatureMg_->GetRootSignature(), psoMg_->GetPipelineState(currentBlendMode_));
    }

    void BaseParticleRenderer::CreateRootSignature() {
        // パーティクル用シェーダーをコンパイルしてリフレクション
        // （自前のシェーダーを持つ派生クラスではそちらが使われる）
        RootSignatureConfig config;
        config.ConfigureSampler("gSampler", SamplerConfig::Linear());

        const std::string name = RenderPassTypeToString(GetRenderPassType());
        BuildShadersAndRootSignature(device_, GetVertexShaderPath(), GetPixelShaderPath(), name, config, "Particle");
        bindings_ = BindingTable::Resolve(*reflectionData_, ParticleBind::kDecls, name);
    }

    bool BaseParticleRenderer::ValidateDrawCall(CpuEmitter* particle) const {
        if (!cmdList_ || !particle) {
            return false;
        }

        uint32_t instanceCount = particle->GetInstanceCount();
        if (instanceCount == 0) {
            return false;
        }

        return true;
    }

    void BaseParticleRenderer::SetupCommonResources(CpuEmitter* particle, D3D12_GPU_DESCRIPTOR_HANDLE textureHandle) {
        BindDrawResources(particle->GetInstancingSrvHandleGPU(), textureHandle, particle->GetDrawSettings());
    }

    void BaseParticleRenderer::BindDrawResources(
        D3D12_GPU_DESCRIPTOR_HANDLE instancingSrv, D3D12_GPU_DESCRIPTOR_HANDLE textureHandle,
        const ParticleDrawSettings& drawSettings, const ParticleMaterialPipeline* material, bool ribbon) {
        const BindingTable& bindings = material ? material->GetBindings() : bindings_;
        ShaderBinder binder(cmdList_, ShaderBinder::Pipeline::Graphics);

        // 柔らかい粒と材質は深度の写しを読む（読まない放出元には「奥に何も無い」テクスチャを差す）
        bool depthReadable = false;
        if (sceneDepth_ && bindings[ParticleBind::gSceneDepthTexture].IsValid()) {
            const D3D12_GPU_VIRTUAL_ADDRESS depthParams = sceneDepth_->GetShaderParams();
            depthReadable = (drawSettings.softness > 0.0f || material) && depthParams != 0;
            binder.Set(bindings[ParticleBind::gSceneDepthTexture],
                depthReadable ? sceneDepth_->AcquireTransparentReadSRV() : sceneDepth_->GetFarTextureSRV());
        }
        if (sceneDepth_ && bindings[ParticleBind::gSceneDepthParams].IsValid()) {
            if (const D3D12_GPU_VIRTUAL_ADDRESS depthParams = sceneDepth_->GetShaderParams(); depthParams != 0) {
                binder.Set(bindings[ParticleBind::gSceneDepthParams], depthParams);
            }
        }
        // 材質は画面の色を読む（合成なしの粒には代わりのテクスチャを差す）
        if (sceneColor_ && bindings[ParticleBind::gSceneColorTexture].IsValid()) {
            binder.Set(bindings[ParticleBind::gSceneColorTexture],
                currentBlendMode_ == BlendMode::kBlendModeNone ? sceneColor_->GetFallbackSRV()
                                                                : sceneColor_->AcquireTransparentReadSRV());
        }
        // ライトの表と空の光は、どの粒にも差す（読むのは光を受ける粒だけ）
        const bool lightReadable = BindLights(binder, bindings) && drawSettings.receiveLight;
        if (uploadRing_ && bindings[ParticleBind::gParticleDraw].IsValid()) {
            binder.Set(bindings[ParticleBind::gParticleDraw], uploadRing_->AllocateConstants(
                ParticleDrawParams::From(drawSettings, depthReadable, lightReadable, ribbon)));
        }

        // インスタンシングリソースを設定
        binder.Set(bindings[ParticleBind::gParticle], instancingSrv);

        // テクスチャを設定
        binder.Set(bindings[ParticleBind::gTexture], textureHandle);

        BindFogResources(binder, bindings);
        binder.ValidateBeforeDraw(bindings);
    }

    bool BaseParticleRenderer::BindLights(ShaderBinder& binder, const BindingTable& bindings) {
        if (!lightManager_ || !uploadRing_ || !bindings[ParticleBind::gLightCounts].IsValid()) {
            return false;
        }
        // 空の光は、定数が有効と言うフレームだけシェーダが読む（空が無ければ、無効の定数を差す）
        if (bindings[ParticleBind::gSkyAmbient].IsValid()) {
            binder.Set(bindings[ParticleBind::gSkyAmbient], skyAmbientCBV_ != 0 ? skyAmbientCBV_
                : uploadRing_->AllocateConstants(DeferredLightingTechnique::SkyAmbientParams{}));
            if (skyIrradianceSHHandle_.ptr != 0) {
                binder.Set(bindings[ParticleBind::gSkyIrradianceSH], skyIrradianceSHHandle_);
            }
        }
        lightManager_->SetLightsToCommandList(
            binder, bindings[ParticleBind::gLightCounts], bindings[ParticleBind::gDirectionalLights],
            bindings[ParticleBind::gLocalLights], bindings[ParticleBind::gLightGridList],
            bindings[ParticleBind::gLightGridCells], bindings[ParticleBind::gLightProfiles],
            bindings[ParticleBind::gLightShadowVolume]);
        return true;
    }

    void BaseParticleRenderer::BindFogResources(ShaderBinder& binder) {
        BindFogResources(binder, bindings_);
    }

    void BaseParticleRenderer::BindFogResources(ShaderBinder& binder, const BindingTable& bindings) {
        // 合成なしは全画面の合成が深度から掛けるので恒等、それ以外は減衰のみ（FogPass が毎フレーム供給する）
        const D3D12_GPU_VIRTUAL_ADDRESS fogCBV =
            (currentBlendMode_ == BlendMode::kBlendModeNone) ? fogDisabledCBV_ : fogCBV_;
        if (fogCBV != 0) {
            binder.Set(bindings[ParticleBind::gFog], fogCBV);
        }
        // ボリュメトリックの格子（定数が格子を使うビューだけ）
        if (fogVolumetric_.IsValid()) {
            binder.Set(bindings[ParticleBind::gVolumetricFogIntegrated], fogVolumetric_.integratedSrv);
            binder.Set(bindings[ParticleBind::gVolumetricFogFarLight], fogVolumetric_.farLightSrv);
            binder.Set(bindings[ParticleBind::gVolumetricFogFarMedia], fogVolumetric_.farMediaCbv);
        }
    }
}
