#include "pch.h"
#include "DeferredLightingTechnique.h"
#include "DeferredLightingBindings.h"
#include "Graphics/Atmosphere/AtmosphereManager.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/Render/GBuffer/GBufferManager.h"
#include "Graphics/Render/RenderManager.h"
#include "Graphics/Render/RenderTarget/RenderTargetManager.h"
#include "Graphics/Render/RenderTarget/RenderTarget.h"
#include "Graphics/Render/Pass/RenderPass.h"
#include "Graphics/Render/Model/BaseModelRenderer.h"
#include "Graphics/Cloud/VolumetricCloudManager.h"
#include "Graphics/Cloud/Shader/CloudShaderConstants.h"
#include "Graphics/RayTracing/RayTracingShadowManager.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/RootSignature/ShaderBinder.h"
#include "Graphics/Texture/TextureManager.h"
#include "Utility/Logger/Logger.h"
#include "Graphics/Water/Surface/WaterShoreMeshDisplacement.h"
#include <cstring>
#include <cassert>

namespace CoreEngine
{
    namespace
    {
        constexpr const char* kFallbackTexture = "white1x1.png";
    }

    // -------------------------------------------------------------------------
    // 今フレームの濡れ跡の値
    // -------------------------------------------------------------------------
    DeferredLightingTechnique::WetSurfaceBinding DeferredLightingTechnique::ResolveWetSurface(
        const WaterSurfaceData* surface, const WaterShoreMeshDisplacement* displacement)
    {
        WetSurfaceBinding wet{};
        if (!surface || surface->regionValid == 0 || surface->wetness.enabled == 0) {
            return wet;
        }
        WetSurfaceConstants& constants = wet.constants;
        constants.enabled = 1;
        constants.bottomHeight = surface->wetness.bottomHeight;
        constants.samplesPerMeter = surface->wetness.samplesPerMeter;
        constants.regionCenterXZ[0] = surface->regionCenterXZ[0];
        constants.regionCenterXZ[1] = surface->regionCenterXZ[1];
        constants.regionHalfExtentXZ[0] = surface->regionHalfExtentXZ[0];
        constants.regionHalfExtentXZ[1] = surface->regionHalfExtentXZ[1];
        static_assert(sizeof(constants.wetness) == sizeof(surface->wetness.wetness),
            "濡れ跡の表の標本数を C++ と HLSL でそろえる");
        std::memcpy(constants.wetness, surface->wetness.wetness, sizeof(constants.wetness));

        // 浜を上がった膜の濡れ跡（岸の格子の頂点の変位と同じフレームに書いたもの）
        if (surface->shoreMeshEnabled != 0 && surface->shoreRunupHeight > 0.0f
            && surface->shoreMeshCellSize > 0.0f && surface->fftOcean.displacementSRV.ptr != 0
            && displacement && displacement->IsInitialized()) {
            constants.swashEnabled = 1;
            constants.swashOriginXZ[0] = surface->shoreMeshOriginXZ[0];
            constants.swashOriginXZ[1] = surface->shoreMeshOriginXZ[1];
            constants.swashTexelsPerMeter = 1.0f / surface->shoreMeshCellSize;
            constants.swashRestHeight = surface->waterHeight;
            wet.swashWetness = displacement->GetWetnessSRV();
        }
        return wet;
    }

    // -------------------------------------------------------------------------
    // 今フレームの空の環境光の値
    // -------------------------------------------------------------------------
    DeferredLightingTechnique::SkyAmbientBinding DeferredLightingTechnique::ResolveSkyAmbient(
        AtmosphereManager* atmosphere)
    {
        SkyAmbientBinding sky{};
        if (!atmosphere) {
            return sky;
        }

        const bool skyAmbientUsable = atmosphere->IsAtmosphereActive()
            && atmosphere->IsSkyAmbientEnabled()
            && atmosphere->IsSkyAmbientReady()
            && atmosphere->GetSkyIrradianceSHSRVHandle().ptr != 0;

        // 空スペキュラ IBL はキューブマップ生成済みのフレームのみ有効
        const bool skySpecularUsable = skyAmbientUsable
            && atmosphere->IsSkySpecularEnabled()
            && atmosphere->IsSkyEnvironmentReady()
            && atmosphere->GetSkySpecularSRVHandle().ptr != 0;

        sky.params.enabled = skyAmbientUsable ? 1u : 0u;
        sky.params.scale = atmosphere->GetSkyAmbientScale();
        sky.params.specularEnabled = skySpecularUsable ? 1u : 0u;
        // SH バッファとキューブマップは AtmosphereManager の初期化時から常にある。
        // 無効なフレームではシェーダーが読まないため内容は問われない
        sky.irradianceSH = atmosphere->GetSkyIrradianceSHSRVHandle();
        sky.specularMap = atmosphere->GetSkySpecularSRVHandle();
        return sky;
    }

    // -------------------------------------------------------------------------
    // ピクセルシェーダーパスを返す
    // -------------------------------------------------------------------------
    const std::wstring& DeferredLightingTechnique::GetPixelShaderPath() const
    {
        static const std::wstring path = L"DeferredLighting.PS.hlsl";
        return path;
    }

    // -------------------------------------------------------------------------
    // ルートシグネチャ設定フック: シャドウ比較サンプラーを追加
    // -------------------------------------------------------------------------
    void DeferredLightingTechnique::OnConfigureRootSignature(RootSignatureConfig& config)
    {
        // PCF シャドウサンプリングに必要な比較サンプラーを s1 に追加
        config.ConfigureSampler("gShadowSampler", SamplerConfig::Shadow());
    }

    // -------------------------------------------------------------------------
    // 初期化
    // -------------------------------------------------------------------------
    void DeferredLightingTechnique::Initialize(GraphicsCore* dxCommon)
    {
        RenderingTechniqueBase::Initialize(dxCommon);
        ResolveBindings();

        // 毎フレーム変わる定数は、使うフレームの UploadRing に置く
        UploadRing& uploadRing = dxCommon->GetUploadRing();
        fallbackCamera_.Initialize(uploadRing);
        deferredView_.Initialize(uploadRing);
        deferredView_.Set(DeferredViewParams{ MathCore::Matrix::Identity(), { 0.0f, 0.0f, 0.0f, 1.0f } });
        waterCausticsDebug_.Initialize(uploadRing);
        wetSurface_.Initialize(uploadRing);
    }

    void DeferredLightingTechnique::ResolveBindings()
    {
        assert(reflectionData_ && "RootSignature 構築後に呼ぶこと");

        // 宣言表とシェーダー実体を突き合わせる。必須リソースの改名・削除、
        // 種別の食い違いはここで throw される（無言で描画が壊れるのを防ぐ）。
        bindings_ = BindingTable::Resolve(
            *reflectionData_, DeferredLightingBind::kDecls, GetTechniqueName());
    }

    // -------------------------------------------------------------------------
    // ライティングパスの実行
    // -------------------------------------------------------------------------
    void DeferredLightingTechnique::Execute(const RenderContext& context, 
                                            D3D12_GPU_DESCRIPTOR_HANDLE& outputSrvHandle)
    {
        if (!IsEnabled() || !context.renderTargetManager || !context.gBufferManager 
            || !context.dxCommon) {
            outputSrvHandle = {};
            return;
        }

        auto* renderTargetManager = context.renderTargetManager;
        auto* gBufferManager = context.gBufferManager;
        auto* cmdList = context.cmdList;

        // 出力先 RenderTarget を名前で取得
        auto* target = renderTargetManager->GetRenderTarget(targetName_);
        if (!target) {
            outputSrvHandle = {};
            return;
        }

        // フルスクリーンクアッドなので深度は束ねず、GBufferPass が書いた深度（後続の GeometryPass/SkyBox が使う）に触れない
        target->Begin(cmdList, { .depth = DepthBinding::None });

        cmdList->SetGraphicsRootSignature(rootSignatureManager_->GetRootSignature());
        cmdList->SetPipelineState(pipelineStateManager_.GetPipelineState(BlendMode::kBlendModeNone));

        // 以降のバインドは全て ShaderBinder 経由。ルートパラメータは初期化時に
        // 解決済み（slots_）なので、描画中に名前で map を引くことはもう無い。
        ShaderBinder binder(cmdList, ShaderBinder::Pipeline::Graphics);

        // ===== G-Buffer SRV のバインド =====
        binder.Set(bindings_[DeferredLightingBind::gAlbedoAO],
            gBufferManager->GetSRVHandle(GBufferManager::Target::AlbedoAO));
        binder.Set(bindings_[DeferredLightingBind::gNormalRoughness],
            gBufferManager->GetSRVHandle(GBufferManager::Target::NormalRoughness));
        binder.Set(bindings_[DeferredLightingBind::gEmissiveMetallic],
            gBufferManager->GetSRVHandle(GBufferManager::Target::EmissiveMetallic));
        binder.Set(bindings_[DeferredLightingBind::gGBufferMotion],
            gBufferManager->GetSRVHandle(GBufferManager::Target::MotionVector));

        // SceneDepth（WorldPosition ターゲット廃止に伴い、深度から復元する）
        if (context.frameBlackboard) {
            D3D12_GPU_DESCRIPTOR_HANDLE depthHandle{};
            if (context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::SceneDepth, depthHandle)) {
                binder.Set(bindings_[DeferredLightingBind::gSceneDepth], depthHandle);
            }
        }

        // ===== カメラ CBV =====
        // カメラ不在フレーム（シーン構築中）でも必ず差す。差さないまま描くと、
        // ルート CBV が未定義の GPU 仮想アドレスを指したままシェーダに読まれ、
        // ページフォルト＝デバイスロストになる。G-Buffer の NormalRoughness は
        // アルファ 1.0 でクリアされるため、空のフレームでもアンリット判定の
        // 早期 return には入らず、全ピクセルが gCamera を読みに行く。
        binder.Set(bindings_[DeferredLightingBind::gCamera],
            (cameraCBVAddress_ != 0) ? cameraCBVAddress_ : fallbackCamera_.Address());

        // ===== 深度復元用 CBV（このビューを描く前に設定した行列） =====
        binder.Set(bindings_[DeferredLightingBind::gDeferredView], deferredView_.Address());

        // ===== ライトバインド（LightManager 経由） =====
        // 未解決スロットは ShaderBinder 側で no-op になるので、ここでの IsValid 判定は不要
        if (context.lightManager) {
            context.lightManager->SetLightsToCommandList(
                binder,
                bindings_[DeferredLightingBind::gLightCounts],
                bindings_[DeferredLightingBind::gDirectionalLights],
                bindings_[DeferredLightingBind::gLocalLights],
                bindings_[DeferredLightingBind::gLightGridList],
                bindings_[DeferredLightingBind::gLightGridCells],
                bindings_[DeferredLightingBind::gLightProfiles],
                RootSlot{} // 影の格子は、不透明な面では読まない
            );
        }

        // ===== 無いときは 1×1 の白を差す SRV =====
        // シェーダは寸法が 1×1 のテクスチャを「このフレームは無し」として扱う
        D3D12_GPU_DESCRIPTOR_HANDLE fallbackTexture{};
        auto orFallback = [&fallbackTexture](D3D12_GPU_DESCRIPTOR_HANDLE handle) {
            if (handle.ptr != 0) {
                return handle;
            }
            if (fallbackTexture.ptr == 0) {
                fallbackTexture = TextureManager::GetInstance().Load(kFallbackTexture).gpuHandle;
            }
            return fallbackTexture;
        };

        // ===== RT シャドウマスク SRV（ライトごとに個別バインド） =====
        for (uint32_t li = 0; li < kMaxRTShadowLights; ++li) {
            binder.Set(bindings_[DeferredLightingBind::gRTShadowMask0 + li], orFallback(rtShadowHandles_[li]));
        }

        // ===== 局所ライトの RT シャドウマスク SRV と、どの枠がどのライトか =====
        for (uint32_t local = 0; local < kMaxRTLocalShadowLights; ++local) {
            binder.Set(bindings_[DeferredLightingBind::gRTLocalShadowMask0 + local], orFallback(localShadowHandles_[local]));
        }
        binder.Set(bindings_[DeferredLightingBind::gRTLocalShadow],
            context.dxCommon->GetUploadRing().AllocateConstants(localShadowSlots_));

        // ===== SSAO・水中コースティクス SRV =====
        binder.Set(bindings_[DeferredLightingBind::gSSAO], orFallback(ssaoHandle_));
        binder.Set(bindings_[DeferredLightingBind::gWaterCaustics], orFallback(waterCausticsHandle_));

        binder.Set(bindings_[DeferredLightingBind::gWaterCausticsDebug], waterCausticsDebug_.Address());
        binder.Set(bindings_[DeferredLightingBind::gWetSurface], wetSurface_.Address());
        binder.Set(bindings_[DeferredLightingBind::gSwashWetness], orFallback(swashWetnessHandle_));

        // ===== 空アンビエント（大気散乱 SH。Sky Light 相当） =====
        {
            // フラグ・スケールを毎フレーム UploadRing に置く
            const SkyAmbientBinding sky = ResolveSkyAmbient(context.atmosphereManager);
            binder.Set(bindings_[DeferredLightingBind::gSkyAmbient],
                context.dxCommon->GetUploadRing().AllocateConstants(sky.params));
            if (sky.irradianceSH.ptr != 0) {
                binder.Set(bindings_[DeferredLightingBind::gSkyIrradianceSH], sky.irradianceSH);
            }
            if (sky.specularMap.ptr != 0) {
                binder.Set(bindings_[DeferredLightingBind::gSkySpecularMap], sky.specularMap);
            }
        }

        // ===== 雲シャドウ =====
        // マップと CB は必ず対で差す。CloudShadowMapPass が生成していないフレームは、
        // 1×1 の白と強さ 0 の CB を差して雲の影を無しにする
        {
            D3D12_GPU_DESCRIPTOR_HANDLE shadowHandle{};
            D3D12_GPU_VIRTUAL_ADDRESS shadowCbv = 0;
            if (context.volumetricCloudManager && context.volumetricCloudManager->AreCloudsActive()) {
                shadowCbv = context.volumetricCloudManager->GetCloudShadowConstantsAddress();
                if (shadowCbv == 0 || !context.frameBlackboard
                    || !context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::CloudShadowMap, shadowHandle)) {
                    shadowHandle = {};
                    shadowCbv = 0;
                }
            }
            if (shadowCbv == 0) {
                shadowCbv = context.dxCommon->GetUploadRing().AllocateConstants(CloudShadowShaderConstants{});
            }
            binder.Set(bindings_[DeferredLightingBind::gCloudShadowMap], orFallback(shadowHandle));
            binder.Set(bindings_[DeferredLightingBind::gCloudShadow], shadowCbv);
        }

        // ===== 動く光の照り返し（DDGI） =====
        // 使わないフレームは 1×1 の白を差し、enabled を 0 にする（シェーダは読まない）
        {
            DDGILightingParams lighting{};
            lighting.enabled = (ddgi_.screen.ptr != 0) ? 1u : 0u;
            lighting.debugView = ddgi_.debugView;
            lighting.intensity = ddgi_.intensity;
            binder.Set(bindings_[DeferredLightingBind::gDDGILighting],
                context.dxCommon->GetUploadRing().AllocateConstants(lighting));
            binder.Set(bindings_[DeferredLightingBind::gDDGIScreen], orFallback(ddgi_.screen));
        }

        // ===== 物の映り込み（レイトレーシング反射） =====
        binder.Set(bindings_[DeferredLightingBind::gRTReflection], orFallback(rtReflectionHandle_));

        // ===== 大量のライトの照明 =====
        binder.Set(bindings_[DeferredLightingBind::gManyLightsDiffuse], orFallback(manyLightsDiffuseHandle_));
        binder.Set(bindings_[DeferredLightingBind::gManyLightsSpecular], orFallback(manyLightsSpecularHandle_));

        // 必須リソースの差し忘れをここで捕まえる（Dev のみ）。
        // 通り抜けると GPU が前フレームの descriptor を読んだ絵が出る。
        binder.ValidateBeforeDraw(bindings_);

        // フルスクリーンクアッドで描画
        DrawFullscreenQuad(cmdList);

        target->End(cmdList);

        // 出力SRVハンドルを設定
        outputSrvHandle = target->GetSRVHandle();
    }
}
