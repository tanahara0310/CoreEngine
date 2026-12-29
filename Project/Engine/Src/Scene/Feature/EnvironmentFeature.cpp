#include "pch.h"
#include "EnvironmentFeature.h"
#include "EngineSystem/EngineSystem.h"
#include "EngineSystem/PlaybackState.h"
#include "Camera/Camera.h"
#include "GameObject/GameObjectManager.h"
#include "GameObject/GameObject.h"
#include "Graphics/Render/SkyBox/SkyBoxComponent.h"
#include "GameObject/Component/Environment/VolumetricCloudComponent.h"
#include "GameObject/Component/Environment/FogVolumeComponent.h"
#include "GameObject/Component/Environment/HeightFogComponent.h"
#include "GameObject/Component/Environment/DynamicDiffuseGIComponent.h"
#include "GameObject/Component/Environment/RayTracedReflectionComponent.h"
#include "GameObject/Component/Environment/RainWeatherComponent.h"
#include "GameObject/Component/Environment/PostProcessComponent.h"
#include "Graphics/Cloud/Settings/CloudCVars.h"
#include "Graphics/Fog/Settings/FogCVars.h"
#include "Graphics/Atmosphere/AtmosphereManager.h"
#include "Graphics/Cloud/VolumetricCloudManager.h"
#include "Graphics/Fog/FogManager.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/Rain/RainCVars.h"
#include "Graphics/Rain/RainSystem.h"
#include "Graphics/RayTracing/GI/RTDynamicDiffuseGI.h"
#include "Graphics/RayTracing/Reflection/RTReflection.h"
#include "Graphics/PostEffect/Effect/PostEffectManager.h"
#include "Graphics/PostEffect/Effect/PostEffectNames.h"
#include "Graphics/PostEffect/Effect/ToneMapping/ToneMapping.h"
#include "Graphics/Render/RenderDomainContext.h"
#include "Scene/SceneEnvironmentIO.h"
#include "Scene/SceneSaveSystem.h"
#include "Utility/CVar/CVar.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/Logger/Logger.h"

#include <algorithm>
#include <vector>

namespace CoreEngine
{
    void EnvironmentFeature::PostSceneInitialize(SceneContext& ctx)
    {
        // シーンが置いていないものだけを自動生成するため、オブジェクトが出そろった後に行う
        SetupEnvironmentObject(ctx);

#ifdef CORE_EDITOR
        // 復元直後の通番を基準にする（そろえないと、開いた直後に読んだ値をそのまま書き戻す）
        lastEnvironmentRevision_ = SceneEnvironmentIO::GetChangeRevision();
        lastEnvironmentText_ = SceneEnvironmentIO::BuildFileText();
#endif
    }

    void EnvironmentFeature::Update(SceneContext& ctx, SceneUpdatePhase phase)
    {
        switch (phase) {
        case SceneUpdatePhase::PostLogic:
            // CVar 側で切り替えた雲・霧・照り返し・雨の有効をチェックへ写してから描画側へ渡す
            FollowToggleCVars();
            // 大気散乱の更新（全ロジック更新後の最新の太陽・カメラ情報を反映する）
            UpdateAtmosphere(ctx);
            // フォグは空・大気の有無に依存しないので、大気更新の成否と無関係に呼ぶ
            UpdateFog(ctx);
            UpdateRain(ctx);
#ifdef CORE_EDITOR
            AutoSaveEnvironment(ctx);
#endif
            break;
        default:
            break;
        }
    }

    void EnvironmentFeature::Finalize([[maybe_unused]] SceneContext& ctx)
    {
#ifdef CORE_EDITOR
        // 書き待ちのまま閉じると最後の調整が消えるので、ここで書き切る
        if (environmentDirty_ && ctx.saveSystem) {
            environmentDirty_ = false;
            SaveEnvironmentIfChanged(ctx);
        }
#endif

        // 雲・霧・照り返し・雨の有効の CVar との結びを外す（この後のオブジェクトの破棄では CVar を書かない）
        if (VolumetricCloudComponent* const cloud = cloud_.Get()) {
            cloud->BindEnabledCVar(nullptr);
        }
        if (HeightFogComponent* const fog = fog_.Get()) {
            fog->BindEnabledCVar(nullptr);
        }
        if (DynamicDiffuseGIComponent* const gi = gi_.Get()) {
            gi->BindEnabledCVar(nullptr);
        }
        if (RayTracedReflectionComponent* const reflection = reflection_.Get()) {
            reflection->BindEnabledCVar(nullptr);
        }
        if (RainWeatherComponent* const rain = rain_.Get()) {
            rain->BindEnabledCVar(nullptr);
        }

        // 局所の霧を次のシーンへ持ち越さない
        auto* domainContext = ctx.engine ? ctx.engine->GetRenderDomainContext() : nullptr;
        if (auto* fogManager = domainContext ? domainContext->GetFogManager() : nullptr) {
            fogManager->GetVolumetric().SetVolumes({});
        }

        // どれも GameObjectManager が所有しているため参照だけ外す
        skyBox_.Reset();
        cloud_.Reset();
        fog_.Reset();
        gi_.Reset();
        reflection_.Reset();
        rain_.Reset();
        postProcess_.Reset();
    }

#ifdef CORE_EDITOR
    void EnvironmentFeature::AutoSaveEnvironment(SceneContext& ctx)
    {
        if (!ctx.saveSystem) {
            return;
        }

        // 再生中に触った分はシーンへ書かない。停止すると再生前のシーンへ組み直すので、
        // 環境だけがファイルに残ると「停止で戻す」と食い違う。
        // 通番は追いかけておき、再生前との差だけを見る
        if (PlaybackStateManager::GetInstance().IsInPlayMode()) {
            lastEnvironmentRevision_ = SceneEnvironmentIO::GetChangeRevision();
            environmentDirty_ = false;
            return;
        }

        const uint64_t revision = SceneEnvironmentIO::GetChangeRevision();
        if (revision != lastEnvironmentRevision_) {
            lastEnvironmentRevision_ = revision;
            lastEnvironmentChange_ = std::chrono::steady_clock::now();
            environmentDirty_ = true;
            return;
        }
        if (!environmentDirty_) {
            return;
        }

        // 動かしている間は書かない（離してから 0.3 秒で 1 回だけ書く）
        constexpr auto kQuietTime = std::chrono::milliseconds(300);
        if (std::chrono::steady_clock::now() - lastEnvironmentChange_ < kQuietTime) {
            return;
        }

        environmentDirty_ = false;
        SaveEnvironmentIfChanged(ctx);
    }

    void EnvironmentFeature::SaveEnvironmentIfChanged(SceneContext& ctx)
    {
        // 書く中身が読み書きした後から変わっていなければ書かない
        std::string text = SceneEnvironmentIO::BuildFileText();
        if (text == lastEnvironmentText_) {
            return;
        }
        if (SceneEnvironmentIO::Save(ctx.saveSystem->GetSceneName())) {
            lastEnvironmentText_ = std::move(text);
        }
    }
#endif

    void EnvironmentFeature::SetupEnvironmentObject(SceneContext& ctx)
    {
        GameObjectManager* const objects = ctx.gameObjectManager;
        if (!objects) {
            return;
        }

        // シーン側が置いた分をまず採る
        SkyBoxComponent* skyBox = objects->FindFirstComponent<SkyBoxComponent>();
        VolumetricCloudComponent* cloud = objects->FindFirstComponent<VolumetricCloudComponent>();
        HeightFogComponent* fog = objects->FindFirstComponent<HeightFogComponent>();
        DynamicDiffuseGIComponent* gi = objects->FindFirstComponent<DynamicDiffuseGIComponent>();
        RayTracedReflectionComponent* reflection = objects->FindFirstComponent<RayTracedReflectionComponent>();
        RainWeatherComponent* rain = objects->FindFirstComponent<RainWeatherComponent>();
        PostProcessComponent* postProcess = objects->FindFirstComponent<PostProcessComponent>();
        if (skyBox && cloud && fog && gi && reflection && rain && postProcess) {
            skyBox_.Set(skyBox);
            cloud_.Set(cloud);
            fog_.Set(fog);
            gi_.Set(gi);
            reflection_.Set(reflection);
            rain_.Set(rain);
            postProcess_.Set(postProcess);
            Logger::GetInstance().Infof(LogCategory::System,
                "EnvironmentFeature: シーンが置いた環境を採用");
            BindComponentToggles();
            return;
        }

        // 足りない分を載せる入れ物を用意する（シーンには保存しない）
        GameObject* host = skyBox ? skyBox->GetOwner() : nullptr;
        if (!host) {
            auto owned = std::make_unique<GameObject>();
            owned->SetName("Environment");
            host = objects->AddObject(std::move(owned));
            if (!host) {
                return;
            }
            host->SetSerializeEnabled(false);
        }

        if (!skyBox) { skyBox = host->AddComponent<SkyBoxComponent>(); }
        if (!cloud) { cloud = host->AddComponent<VolumetricCloudComponent>(); }
        if (!fog) { fog = host->AddComponent<HeightFogComponent>(); }
        if (!gi) { gi = host->AddComponent<DynamicDiffuseGIComponent>(); }
        if (!reflection) { reflection = host->AddComponent<RayTracedReflectionComponent>(); }
        if (!rain) { rain = host->AddComponent<RainWeatherComponent>(); }
        if (!postProcess) { postProcess = host->AddComponent<PostProcessComponent>(); }
        skyBox_.Set(skyBox);
        cloud_.Set(cloud);
        fog_.Set(fog);
        gi_.Set(gi);
        reflection_.Set(reflection);
        rain_.Set(rain);
        postProcess_.Set(postProcess);

        BindComponentToggles();

        Logger::GetInstance().Infof(LogCategory::System,
            "EnvironmentFeature: 既定の環境（空・雲・霧・照り返し・反射・雨・ポストエフェクト）を {} に載せた",
            host->GetName());
    }

    void EnvironmentFeature::BindComponentToggles()
    {
        // チェックを CVar に合わせてから、チェックの切り替えが CVar へ写るよう結ぶ
        const auto bind = [](CVarToggleComponent* component, CVar<bool>& cvar, uint32_t& revision) {
            if (!component) {
                return;
            }
            component->SetEnabled(cvar.Get());
            component->BindEnabledCVar(&cvar);
            revision = cvar.GetRevision();
            };
        bind(cloud_.Get(), CloudCVars::Enabled, cloudEnabledRevision_);
        bind(fog_.Get(), FogCVars::Enabled, fogEnabledRevision_);
        bind(gi_.Get(), RTDynamicDiffuseGI::EnabledCVar(), giEnabledRevision_);
        bind(reflection_.Get(), RTReflection::EnabledCVar(), reflectionEnabledRevision_);
        bind(rain_.Get(), RainCVars::Enabled, rainEnabledRevision_);
        if (RainWeatherComponent* const rain = rain_.Get()) {
            rain->GetSimulation().Reset();
        }
    }

    void EnvironmentFeature::FollowToggleCVars()
    {
        const auto follow = [](IComponent* component, const CVar<bool>& cvar, uint32_t& revision) {
            if (!component || cvar.GetRevision() == revision) {
                return;
            }
            revision = cvar.GetRevision();
            // コンポーネントの OnEnable / OnDisable が書いた値（オブジェクトのアクティブの切り替えを含む）なら、チェックはそのまま
            if (cvar.Get() != component->IsActiveAndEnabled()) {
                component->SetEnabled(cvar.Get());
            }
            };
        follow(cloud_.Get(), CloudCVars::Enabled, cloudEnabledRevision_);
        follow(fog_.Get(), FogCVars::Enabled, fogEnabledRevision_);
        follow(gi_.Get(), RTDynamicDiffuseGI::EnabledCVar(), giEnabledRevision_);
        follow(reflection_.Get(), RTReflection::EnabledCVar(), reflectionEnabledRevision_);
        follow(rain_.Get(), RainCVars::Enabled, rainEnabledRevision_);
    }

    void EnvironmentFeature::UpdateRain(SceneContext& ctx)
    {
        RainWeatherComponent* const rain = rain_.Get();
        auto* const domainContext = ctx.engine ? ctx.engine->GetRenderDomainContext() : nullptr;
        if (!rain || !RainCVars::Enabled.Get() || !domainContext || !domainContext->EnsureRainInitialized()) {
            return;
        }
        // 停止中は始めの姿のまま。再生すると時間が進む
        RainSimulation& simulation = rain->GetSimulation();
        if (PlaybackStateManager::GetInstance().IsEditing()) {
            simulation.Reset();
        } else {
            simulation.Step(Time::DeltaTime());
        }
        domainContext->GetRainSystem()->Update(simulation.GetWeather());
    }

    void EnvironmentFeature::UpdateAtmosphere(SceneContext& ctx)
    {
        // 空（SkyBox）が無いシーンでは AtmosphereManager を非アクティブのままにし、
        // LUT 生成・Aerial Perspective 合成をスキップさせる
        if (!skyBox_.Get()) {
            return;
        }

        auto* domainContext = ctx.engine->GetRenderDomainContext();
        auto* atmosphereManager = domainContext ? domainContext->GetAtmosphereManager() : nullptr;
        if (!atmosphereManager) {
            return;
        }

        // ゲームビューカメラ基準で太陽情報とカメラ高度を反映する
        Vector3 cameraPosition{};
        Matrix4x4 viewMatrix = MathCore::Matrix::Identity();
        Matrix4x4 projMatrix = MathCore::Matrix::Identity();
        if (const Camera* camera = ctx.gameViewCamera3D) {
            cameraPosition = camera->GetPosition();
            viewMatrix = camera->GetViewMatrix();
            projMatrix = camera->GetProjectionMatrix();
        }
        atmosphereManager->Update(cameraPosition, viewMatrix, projMatrix,
                                  ctx.engine->GetService<LightManager>());

        // 照明駆動露出: 大気が解析した「シーン照明の代表輝度」を ToneMapping へ毎フレーム供給する。
        // カメラの向き（画面の構図）に露出が影響されなくなる（供給が無いシーンは画面平均測光へ
        // 自動フォールバックするため、大気非対応シーンではこの呼び出し自体が無くてよい）
        if (auto* postEffect = ctx.engine->GetService<PostEffectManager>()) {
            if (auto* toneMapping = postEffect->GetEffect<ToneMapping>(PostEffectNames::ToneMapping)) {
                toneMapping->SetSceneIlluminationLuminance(
                    atmosphereManager->GetSceneIlluminationLuminance());
            }
        }

        // 大気散乱の直後に雲を更新する（大気モード時のみ、という既存ガードの内側なので追加ガード不要）。
        // 雲は太陽情報・カメラ高度を AtmosphereManager から取得するため、大気 Update の後に呼ぶ。
        if (auto* cloudManager = domainContext->GetVolumetricCloudManager()) {
            cloudManager->Update(cameraPosition, viewMatrix, projMatrix,
                                 atmosphereManager, Time::DeltaTime());
        }
    }

    void EnvironmentFeature::UpdateFog(SceneContext& ctx)
    {
        // フォグは空・大気を必要としないため、UpdateAtmosphere と違って
        // SkyBox の有無でガードしない（大気非対応シーンでもフォグは使える）。
        auto* domainContext = ctx.engine ? ctx.engine->GetRenderDomainContext() : nullptr;
        auto* fogManager = domainContext ? domainContext->GetFogManager() : nullptr;
        if (!fogManager) {
            return;
        }

        // 太陽内散乱に要るのは向きだけなので、サービスではなく値を渡す
        // （FogManager に LightManager を持たせない）。大気の太陽ライトを最優先し、
        // 無ければ最初の平行光を使う（大気非対応シーンでも内散乱が効く）
        Vector3 sunDirection{ 0.0f, -1.0f, 0.0f };
        bool hasSun = false;
        if (auto* lightManager = ctx.engine->GetService<LightManager>()) {
            const Light* sun = lightManager->GetAtmosphereSunLight();
            if (!sun) {
                sun = lightManager->GetDirectionalLight(0);
            }
            if (sun && sun->enabled) {
                sunDirection = sun->direction;
                hasSun = true;
            }
        }

        // 固定色のフォグは、基準輝度より暗いシーン照明の分だけ暗くする（大気のあるシーンのみ）
        float illuminationScale = 1.0f;
        if (FogCVars::FollowIllumination.Get() && skyBox_.Get()) {
            auto* atmosphereManager = domainContext->GetAtmosphereManager();
            auto* postEffect = ctx.engine->GetService<PostEffectManager>();
            auto* toneMapping = postEffect
                ? postEffect->GetEffect<ToneMapping>(PostEffectNames::ToneMapping) : nullptr;
            if (atmosphereManager && toneMapping) {
                illuminationScale = std::clamp(
                    atmosphereManager->GetSceneIlluminationLuminance()
                        / std::max(toneMapping->GetReferenceLuminance(), 1.0e-6f),
                    0.0f, 1.0f);
            }
        }

        // このフレームはフォグを使うと宣言する（実際に合成するかは r.Fog.Enabled 次第）。
        // 深度復元用の行列とカメラ位置は FrameViews から FogPass が取るのでここでは渡さない。
        fogManager->Update(sunDirection, hasSun, illuminationScale);

        // 局所の霧は毎フレーム集め直す（動かした・消した・無効にしたものがそのまま効く）
        std::vector<VolumetricFogVolumeDesc> volumes;
        if (ctx.gameObjectManager) {
            ctx.gameObjectManager->ForEachComponent<FogVolumeComponent>(
                [&volumes](FogVolumeComponent& volume) {
                    if (volume.IsActiveAndEnabled()) {
                        volumes.push_back(volume.BuildDesc());
                    }
                });
        }
        fogManager->GetVolumetric().SetVolumes(volumes);
    }
}
