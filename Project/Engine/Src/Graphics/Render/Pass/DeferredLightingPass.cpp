#include "pch.h"
#include "DeferredLightingPass.h"

#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Render/RenderingTechnique/Lighting/DeferredLightingTechnique.h"
#include "Graphics/Render/RenderingTechnique/RenderingTechniqueManager.h"
#include "Graphics/Render/RenderingTechnique/RenderingTechniqueNames.h"
#include "Graphics/Render/GBuffer/GBufferManager.h"
#include "Graphics/Render/RenderTarget/OffscreenRenderTarget.h"
#include "Graphics/Render/RenderTarget/RenderTarget.h"
#include "Graphics/Render/RenderTarget/RenderTargetManager.h"
#include "Graphics/Render/RenderManager.h"
#include "Camera/View/ViewInfo.h"
#include "Graphics/Texture/TextureManager.h"
#include "Graphics/Render/Model/BaseModelRenderer.h"
#include "Graphics/RayTracing/RayTracingShadowManager.h"
#include "Graphics/RayTracing/Effect/RTEffectSet.h"
#include "Graphics/RayTracing/GI/RTDynamicDiffuseGI.h"
#include "Graphics/Render/Pass/RTAOPass.h"
#include "Graphics/Render/Pass/RTShadowPass.h"
#include "Graphics/Render/RenderingTechnique/Lighting/WaterCausticsTechnique.h"
#include "Graphics/Water/RayTracing/WaterCausticsRayTracingManager.h"
#include "Graphics/Water/Surface/WaterShoreMeshDisplacement.h"
#include "Utility/Logger/Logger.h"
#include "Graphics/Render/RenderGraph.h"

#include <cstring>
#include "Camera/Camera.h"
#include "Math/MathCore.h"

#include <cmath>

namespace CoreEngine
{
    namespace
    {
        /// @brief 空を描くときに背景の画素へ先に書いておく色（空がその上を塗る）
        constexpr Vector4 kSkyUnderlayColor = { 0.1f, 0.25f, 0.5f, 1.0f };

        /// @brief sRGB の 1 成分をリニアへ直す
        float SrgbChannelToLinear(float value)
        {
            return (value <= 0.04045f) ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
        }
    }

    Vector4 ResolveViewBackgroundColor(const Camera* camera)
    {
        if (!camera || camera->GetBackground().type != CameraBackgroundType::SolidColor) {
            return kSkyUnderlayColor;
        }
        const Vector4& color = camera->GetBackground().color;
        return { SrgbChannelToLinear(color.x), SrgbChannelToLinear(color.y), SrgbChannelToLinear(color.z), 1.0f };
    }

    void DeferredLightingPass::DeclareResources(RenderGraphBuilder& builder, const RenderContext& context)
    {
        // GBuffer / SSAO / RTShadow / SceneDepth を読み、SceneColor を生成する。
        builder.Read(FrameBlackboard::SceneDepth, D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferAlbedoAO, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferNormalRoughness, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::GBufferEmissiveMetallic, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        // モーションベクターの a（動く物の印）を濡れ跡に使う
        builder.Read(FrameBlackboard::GBufferMotionVector, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        if (context.viewSettings.enableSSAO) {
            builder.Read(IsRayTracedAOSelected(context) ? FrameBlackboard::RTAO : FrameBlackboard::SSAO,
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
        builder.Read(FrameBlackboard::WaterCaustics, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        builder.Read(FrameBlackboard::RTWaterCaustics, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        // 画素ごとの動く光の照り返し（DDGIScreenPass が書く。点を測っていないフレームは登録されない）
        builder.Read(FrameBlackboard::DDGIScreen, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        // レイで求めた物の映り込み（RTReflectionTracePass が書く。撃っていないフレームは登録されない）
        builder.Read(FrameBlackboard::RTReflection, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        if (context.viewSettings.enableRTShadow) {
            DeclareRTShadowMasks(builder, context, false);
        }
        // 雲シャドウ（CloudShadowMapPass が生成。雲を使わないシーンでは登録されない）
        builder.Read(FrameBlackboard::CloudShadowMap, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        builder.Write(FrameBlackboard::SceneColor, D3D12_RESOURCE_STATE_RENDER_TARGET);
    }

    void DeferredLightingPass::ConfigureForView(const RenderContext& context)
    {
        SetRenderTargetName(context.viewSettings.sceneColorTargetName);
    }

    void DeferredLightingPass::Setup(const RenderContext& context)
    {
        if (!context.renderingTechniqueManager) {
            return;
        }

        auto* deferredLighting = context.renderingTechniqueManager->GetTechnique<DeferredLightingTechnique>(
            RenderingTechniqueNames::DeferredLighting);
        if (!deferredLighting) {
            return;
        }

        // 出力先レンダーターゲット名を設定
        deferredLighting->SetRenderTargetName(targetName_);

        // ===== カメラ CBV アドレス =====
        // ViewInfo は毎フレーム組み直されるので、ここから取る限り古くならない。
        // 以前は BaseModelRenderer のキャッシュから取っていたが、あれはエンジン寿命の
        // オブジェクトがシーン寿命のカメラ定数バッファのアドレスを持ち続ける形だった。
        // 更新は RenderManager::DrawGBufferPass の中でしか起きず、不透明モデルが
        // 1 つも無いフレーム（シーンロード中・既定の床を切ったシーン）は素通りするため、
        // シーン切り替えで解放済みのアドレスがそのまま root CBV へ差されていた
        // （D3D12 ERROR #710 SET_ROOT_CONSTANT_BUFFER_VIEW_INVALID）。
        if (context.frameViews) {
            const ViewInfo& view = context.frameViews->Get(context.viewSettings.viewType);
            deferredLighting->SetCameraCBVAddress(view.isValid ? view.cameraCBV : 0);
            // カメラがあるうちに位置を控えておく。カメラ不在フレームでは、これを詰めた
            // フォールバック CBV が gCamera へ差される（未バインドのまま描かないため）。
            if (view.isValid) {
                deferredLighting->UpdateFallbackCameraPosition(view.position);
            }
        }

        // ===== ビューごとの定数（深度復元の逆行列・背景色）を毎回設定 =====
        // 実行中のビューの ViewInfo から取る。逆行列は ViewInfo 構築時に 1 回だけ計算済み。
        if (context.frameViews) {
            const ViewInfo& view = context.frameViews->Get(context.viewSettings.viewType);
            if (view.isValid) {
                deferredLighting->SetViewParams(view.invViewProjection, ResolveViewBackgroundColor(view.camera));
            }
        }

        // ===== RT シャドウマスクの設定（ライトごとに独立） =====
        D3D12_GPU_DESCRIPTOR_HANDLE mainLightMask{}; // フォワード受影用（メインライトのマスク）
        RayTracingShadowManager* rtShadow = FindRTEffect<RayTracingShadowManager>(context);
        if (rtShadow && rtShadow->IsInitialized()) {
            constexpr auto viewId = RayTracingShadowManager::ViewID::GameView;
            // 全ライト分のハンドルをリセットしてから有効なものをセット
            for (uint32_t li = 0; li < RayTracingShadowManager::kMaxDirectionalLights; ++li) {
                deferredLighting->SetRTShadowHandle({}, li);
            }
            for (uint32_t li = 0; li < RayTracingShadowManager::kMaxDirectionalLights; ++li) {
                if (rtShadow->IsDispatchedThisFrame(viewId, li)) {
                    auto srvHandle = rtShadow->GetShadowSRVHandle(viewId, li);
                    if (srvHandle.ptr != 0) {
                        deferredLighting->SetRTShadowHandle(srvHandle, li);
                        if (li == 0) {
                            mainLightMask = srvHandle;
                        }
                    }
                }
            }
            // 局所ライトは、今フレームに撃った枠だけマスクとライトの対応を渡す
            for (uint32_t local = 0; local < RayTracingShadowManager::kMaxLocalLights; ++local) {
                const uint32_t slot = RayTracingShadowManager::kLocalSlotBegin + local;
                const RayTracingShadowManager::LocalShadowSlot& localSlot = rtShadow->GetLocalShadowSlot(local);
                D3D12_GPU_DESCRIPTOR_HANDLE srvHandle{};
                if (localSlot.active && rtShadow->IsDispatchedThisFrame(viewId, slot)) {
                    srvHandle = rtShadow->GetShadowSRVHandle(viewId, slot);
                }
                deferredLighting->SetRTLocalShadow(local, srvHandle, localSlot.shaderKey);
            }
        } else {
            for (uint32_t li = 0; li < RayTracingShadowManager::kMaxDirectionalLights; ++li) {
                deferredLighting->SetRTShadowHandle({}, li);
            }
            for (uint32_t local = 0; local < RayTracingShadowManager::kMaxLocalLights; ++local) {
                deferredLighting->SetRTLocalShadow(local, {}, DeferredLightingTechnique::kNoRTLocalShadowKey);
            }
        }

        // ===== フォワード描画物（葉・草・水面等）の受影用にマスクを共有 =====
        // gRTShadowMask(t6) としてバインドされる。マスク未提供フレームは white1x1 に戻し、
        // シェーダ側の寸法ガード（1x1→影なし）へ倒す（t6 未バインドを防ぐ）。
        // 空の環境光と動く光の照り返しも DeferredLighting と同じ値を差す
        if (context.renderManager) {
            if (mainLightMask.ptr == 0) {
                mainLightMask = TextureManager::GetInstance().Load("white1x1.png").gpuHandle;
            }
            const DeferredLightingTechnique::SkyAmbientBinding sky =
                DeferredLightingTechnique::ResolveSkyAmbient(context.atmosphereManager);
            const D3D12_GPU_VIRTUAL_ADDRESS skyAmbientCBV = context.dxCommon
                ? context.dxCommon->GetUploadRing().AllocateConstants(sky.params)
                : 0;
            DDGILightingResources ddgi{};
            if (const RTDynamicDiffuseGI* gi = FindRTEffect<RTDynamicDiffuseGI>(context)) {
                ddgi = gi->GetLightingResources(context.frameNumber);
            }
            const D3D12_GPU_VIRTUAL_ADDRESS ddgiVolumeCBV = context.dxCommon
                ? context.dxCommon->GetUploadRing().AllocateConstants(ddgi.volume)
                : 0;
            for (auto passType : { RenderPassType::Model, RenderPassType::SkinnedModel }) {
                if (auto* renderer = context.renderManager->GetRendererAs<BaseModelRenderer>(passType)) {
                    renderer->SetRTShadowMask(mainLightMask);
                    renderer->SetSkyAmbient(skyAmbientCBV, sky.irradianceSH, sky.specularMap);
                    renderer->SetDDGI(ddgiVolumeCBV, ddgi.irradiance, ddgi.distance, ddgi.probeData);
                }
            }
        }

        // ===== 動く光の照り返し（DDGI）。DDGIScreenPass が画面の画像を書いたときだけ読む =====
        {
            DeferredLightingTechnique::DDGIBinding ddgi{};
            if (const RTDynamicDiffuseGI* gi = FindRTEffect<RTDynamicDiffuseGI>(context)) {
                ddgi.debugView = static_cast<uint32_t>(gi->GetSettings().debugView);
                ddgi.intensity = gi->GetSettings().intensity;
                if (context.frameBlackboard) {
                    context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::DDGIScreen, ddgi.screen);
                }
            }
            deferredLighting->SetDDGI(ddgi);
        }

        // ===== 物の映り込み。RTReflectionTracePass がレイを撃ったときだけ読む =====
        {
            D3D12_GPU_DESCRIPTOR_HANDLE reflection{};
            if (!context.frameBlackboard
                || !context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::RTReflection, reflection)) {
                reflection = {};
            }
            deferredLighting->SetRTReflectionHandle(reflection);
        }

        // ===== 環境光の遮りの SRV を渡す（RTAO を選んだフレームは RTAO、ほかは SSAOPass の出力） =====
        D3D12_GPU_DESCRIPTOR_HANDLE ssaoHandle{};
        bool hasBlackboardSSAO = false;
        if (context.frameBlackboard) {
            const char* aoName = IsRayTracedAOSelected(context) ? FrameBlackboard::RTAO : FrameBlackboard::SSAO;
            hasBlackboardSSAO = context.frameBlackboard->TryGetSrvHandle(aoName, ssaoHandle);
        }

        if (hasBlackboardSSAO) {
            deferredLighting->SetSSAOHandle(ssaoHandle);
        } else {
            deferredLighting->SetSSAOHandle({});
        }

        D3D12_GPU_DESCRIPTOR_HANDLE waterCausticsHandle{};
        D3D12_GPU_DESCRIPTOR_HANDLE rtWaterCausticsHandle{};
        bool hasWaterCaustics = false;
        bool hasRTWaterCaustics = false;
        if (context.frameBlackboard) {
            hasWaterCaustics = context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::WaterCaustics, waterCausticsHandle);
            hasRTWaterCaustics = context.frameBlackboard->TryGetSrvHandle(FrameBlackboard::RTWaterCaustics, rtWaterCausticsHandle);
        }

        auto* caustics = context.renderingTechniqueManager->GetTechnique<WaterCausticsTechnique>(
            RenderingTechniqueNames::WaterCaustics);

        // コースティクスの合成入力を決める。テクニックが無効なら合成しない。
        // 生成方式（RT / スクリーンスペース）は Backend で明示的に選ぶ
        // （RT 出力があるだけで無条件優先すると、RT が 1 ピクセルも出さない状況で
        //  スクリーンスペース版へフォールバックできず完全に消える）。
        const bool causticsEnabled = (caustics == nullptr) || caustics->IsEnabled();
        const bool preferRayTracing =
            (caustics == nullptr) || caustics->GetBackend() == WaterCausticsTechnique::Backend::RayTracing;

        bool usingRT = false;
        if (!causticsEnabled) {
            deferredLighting->SetWaterCausticsHandle({});
        } else if (preferRayTracing && hasRTWaterCaustics) {
            usingRT = true;
            deferredLighting->SetWaterCausticsHandle(rtWaterCausticsHandle);
        } else if (!preferRayTracing && hasWaterCaustics) {
            deferredLighting->SetWaterCausticsHandle(waterCausticsHandle);
        } else if (hasRTWaterCaustics) {
            // 選択した方式の出力が未生成のフレームは、もう一方があればそれで代替する
            usingRT = true;
            deferredLighting->SetWaterCausticsHandle(rtWaterCausticsHandle);
        } else if (hasWaterCaustics) {
            deferredLighting->SetWaterCausticsHandle(waterCausticsHandle);
        } else {
            deferredLighting->SetWaterCausticsHandle({});
        }

        {
            DeferredLightingTechnique::WaterCausticsDebugSettings debugSettings{};
            if (caustics) {
                debugSettings.debugViewMode = caustics->GetParams().debugViewMode;
                debugSettings.debugDisplayScale = caustics->GetParams().debugDisplayScale;
            }

            // ===== 水中ライティング（直接光の二重計上排除） =====
            // RT コースティクス（＝完全な透過直接光）が合成されるフレームのみ、
            // 水中ピクセルのメインライト直接光を置換しアンビエントを Beer–Lambert で減衰させる。
            // スクリーンスペース版は透過直接光の全量を持たない（模様のみ）ため置換しない。
            const WaterSurfaceData* surface = context.waterSurfaceState;
            const WaterCausticsRayTracingManager* rtCaustics = FindRTEffect<WaterCausticsRayTracingManager>(context);
            if (usingRT && surface && surface->regionValid != 0 && rtCaustics) {
                const WaterCausticsRayTracingSettings& rtSettings = rtCaustics->GetSettings();
                debugSettings.waterVolumeEnabled = 1;
                debugSettings.waterHeight = surface->waterHeight;
                debugSettings.regionCenterXZ[0] = surface->regionCenterXZ[0];
                debugSettings.regionCenterXZ[1] = surface->regionCenterXZ[1];
                debugSettings.regionHalfExtentXZ[0] = surface->regionHalfExtentXZ[0];
                debugSettings.regionHalfExtentXZ[1] = surface->regionHalfExtentXZ[1];
                debugSettings.absorptionCoeff[0] = rtSettings.absorptionCoeff[0];
                debugSettings.absorptionCoeff[1] = rtSettings.absorptionCoeff[1];
                debugSettings.absorptionCoeff[2] = rtSettings.absorptionCoeff[2];
            }
            deferredLighting->SetWaterCausticsDebugSettings(debugSettings);
        }

        // ===== 濡れ跡（水が引いたあとの濡れた面） =====
        {
            DeferredLightingTechnique::WetSurfaceConstants wetSurface{};
            D3D12_GPU_DESCRIPTOR_HANDLE swashWetness{};
            const WaterSurfaceData* surface = context.waterSurfaceState;
            if (surface && surface->regionValid != 0 && surface->wetness.enabled != 0) {
                wetSurface.enabled = 1;
                wetSurface.bottomHeight = surface->wetness.bottomHeight;
                wetSurface.samplesPerMeter = surface->wetness.samplesPerMeter;
                wetSurface.regionCenterXZ[0] = surface->regionCenterXZ[0];
                wetSurface.regionCenterXZ[1] = surface->regionCenterXZ[1];
                wetSurface.regionHalfExtentXZ[0] = surface->regionHalfExtentXZ[0];
                wetSurface.regionHalfExtentXZ[1] = surface->regionHalfExtentXZ[1];
                static_assert(sizeof(wetSurface.wetness) == sizeof(surface->wetness.wetness),
                    "濡れ跡の表の標本数を C++ と HLSL でそろえる");
                std::memcpy(wetSurface.wetness, surface->wetness.wetness, sizeof(wetSurface.wetness));

                // 浜を上がった膜の濡れ跡（岸の格子の頂点の変位と同じフレームに書いたもの）
                const WaterShoreMeshDisplacement* displacement = context.waterShoreMeshDisplacement;
                if (surface->shoreMeshEnabled != 0 && surface->shoreRunupHeight > 0.0f
                    && surface->shoreMeshCellSize > 0.0f && surface->fftOcean.displacementSRV.ptr != 0
                    && displacement && displacement->IsInitialized()) {
                    wetSurface.swashEnabled = 1;
                    wetSurface.swashOriginXZ[0] = surface->shoreMeshOriginXZ[0];
                    wetSurface.swashOriginXZ[1] = surface->shoreMeshOriginXZ[1];
                    wetSurface.swashTexelsPerMeter = 1.0f / surface->shoreMeshCellSize;
                    wetSurface.swashRestHeight = surface->waterHeight;
                    swashWetness = displacement->GetWetnessSRV();
                }
            }
            deferredLighting->SetWetSurfaceConstants(wetSurface);
            deferredLighting->SetSwashWetnessHandle(swashWetness);
        }

        if (caustics && caustics->GetParams().debugLogEnabled != 0) {
            Logger::GetInstance().Infof(
                LogCategory::Graphics,
                LogSubCategory::Pipeline,
                "DeferredLightingPass: WaterCaustics input approx=0x{:X} hasApprox={} rt=0x{:X} hasRT={} enabled={} backend={} usingRT={} debugViewMode={} debugScale={:.2f}",
                waterCausticsHandle.ptr,
                hasWaterCaustics,
                rtWaterCausticsHandle.ptr,
                hasRTWaterCaustics,
                causticsEnabled,
                static_cast<uint32_t>(caustics->GetBackend()),
                usingRT,
                caustics->GetParams().debugViewMode,
                caustics->GetParams().debugDisplayScale);
        }
    }

    void DeferredLightingPass::Execute(const RenderContext& context)
    {
        // 必須コンポーネントの確認
        if (!context.renderingTechniqueManager || !context.renderTargetManager
            || !context.gBufferManager || !context.dxCommon) {
            return;
        }

        auto* deferredLighting = context.renderingTechniqueManager->GetTechnique<DeferredLightingTechnique>(
            RenderingTechniqueNames::DeferredLighting);
        if (!deferredLighting) {
            return;
        }

        // GBuffer / SSAO / Shadow の情報からシーンカラーを生成する。
        D3D12_GPU_DESCRIPTOR_HANDLE outputHandle{};
        deferredLighting->Execute(context, outputHandle);

        // 結果を Blackboard に公開する。
        if (outputHandle.ptr != 0) {
            auto* target = context.renderTargetManager->GetRenderTarget(targetName_);

            if (context.frameBlackboard) {
                context.frameBlackboard->SetResource(
                    FrameBlackboard::SceneColor,
                    outputHandle,
                    target ? &target->Resource() : nullptr);
            }
        }
    }
}

