#include "pch.h"
#include "WaterSystem.h"

#include <algorithm>
#include <cmath>

#include "EngineSystem/EngineSystem.h"
#include "GameObject/GameObjectManager.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/Material/MaterialInstance.h"
#include "Graphics/Model/ModelManager.h"
#include "Graphics/Render/Model/VertexAnimation.h"
#include "Graphics/Render/RenderDomainContext.h"
#include "Graphics/Water/Foam/WaterObjectFoam.h"
#include "Graphics/Water/Query/WaterHeightQueryManager.h"
#include "Graphics/Water/Surface/WaterRenderResources.h"
#include "Graphics/Water/Surface/WaterShoreMeshDisplacement.h"
#include "Graphics/Water/Surface/WaterSurfaceComponent.h"
#include "Graphics/Water/System/WaterFrameContext.h"
#include "Graphics/Water/WaterProfile.h"
#include "Scene/Feature/SceneFeatureRegistry.h"
#ifdef CORE_EDITOR
#include "Editor/Water/WaterEditorPanel.h"
#endif
#include "Utility/FrameRate/Time.h"
#include "Utility/Logger/Logger.h"

SCENE_FEATURE_REGISTER("WaterRender", [] { return std::make_unique<CoreEngine::WaterSystem>(); })

namespace CoreEngine
{
    namespace {
        /// @brief 診断ログの出力間隔（フレーム）
        constexpr uint32_t kDiagnosticsLogInterval = 120u;

        /// @brief 水際が上がる高さの、平均に対する上限の倍率（WaterShoreRunup.hlsli の kRunupMaxHeightScale と同じ）
        constexpr float kShoreRunupMaxHeightScale = 2.2f;

        /// @brief 沖から寄せる波の、高さの倍率の上限（WaterShoreRunup.hlsli の kShoreWaveMaxHeightScale と同じ）
        constexpr float kShoreWaveMaxHeightScale = 2.42f;
        /// @brief 波の高さ ÷ 水深がこれに届くと砕ける（WaterPhysics.hlsli の kWaterBreakingIndex と同じ）
        constexpr float kShoreWaveBreakingIndex = 0.78f;
        /// @brief 沖から寄せる波を描く水深の上限 [m]（WaterShoreRunup.hlsli の kShoreWaveMaxDepth と同じ）
        constexpr float kShoreWaveMaxDepth = 12.0f;

        /// @brief r.Water.Shore.WaveHeight の高さになる、60m より長い波の有義波高 [m]（海況「穏やかな入り江」）
        constexpr float kShoreWaveReferenceLongWaveHeight = 0.4f;

        /// @brief 沖から寄せる波の、水深 kShoreWaveMaxDepth での高さの平均 [m]
        /// @param heightAtReference 60m より長い波の有義波高が kShoreWaveReferenceLongWaveHeight のときの高さ [m]
        /// @param longWaveHeight 60m より長い波（カスケード 0）の有義波高 [m]
        /// @details 60m より長い波の高さに比例させ、水深 kShoreWaveMaxDepth で砕ける高さを上限にする
        float ComputeShoreWaveMeanHeight(float heightAtReference, float longWaveHeight)
        {
            const float height = heightAtReference * (std::max)(longWaveHeight, 0.0f) / kShoreWaveReferenceLongWaveHeight;
            return (std::min)(height, kShoreWaveBreakingIndex * kShoreWaveMaxDepth);
        }

        /// @brief 沖から寄せる波の峰のいちばん高い所 [m]
        /// @details いちばん高い波の高さ s·H·(水深上限 / d)^(1/4) が、砕ける高さ γ·d に届く水深での高さ。
        ///          その水深が水深上限より深いときは、水深上限で砕ける高さ
        float ComputeShoreWaveMaxCrestHeight(float meanHeight)
        {
            const float offshoreHeight = kShoreWaveMaxHeightScale * meanHeight;
            const float breakingHeight = std::pow(kShoreWaveBreakingIndex, 0.2f) * std::pow(offshoreHeight, 0.8f) * std::pow(kShoreWaveMaxDepth, 0.2f);
            return (std::min)(breakingHeight, kShoreWaveBreakingIndex * kShoreWaveMaxDepth);
        }

        /// @brief 沖から寄せる波があるときの、砕けて進む段のいちばん高い所 [m]
        ///        （WaterShoreRunup.hlsli の kRunupBoreHeightRatio × kRunupBoreDepthWithShoreWaves）
        constexpr float kShoreWaveBoreMaxHeight = 1.2f;

        /// @brief 水面を描いているか（コンポーネントとオブジェクトの両方が有効）
        bool IsWaterActive(const WaterSurfaceComponent& waterPlane)
        {
            const GameObject* const owner = waterPlane.GetOwner();
            return waterPlane.IsEnabled() && owner && owner->IsActive();
        }
    }

    WaterSystem::WaterSystem(const Config& config)
        : config_(config) {
    }

    WaterSystem::~WaterSystem() = default;

    void WaterSystem::Initialize(SceneContext& ctx)
    {
        // 水面の描画に使うマネージャ（水面のレイトレ・FFT の海・泡）は、水面のあるシーンで初めて作る
        RenderDomainContext* const domain = ctx.engine ? ctx.engine->GetRenderDomainContext() : nullptr;
        if (domain) {
            domain->EnsureWaterInitialized();
        }

        AcquireWaterPlane(ctx);
        const WaterSettings& settings = RefreshSettings();
        if (domain) {
            // FFT の海のスペクトルは設定が変わったときだけ作り直す
            wave_.ApplyModelSettings(*domain, settings.waves);
        }

#ifdef CORE_EDITOR
        // 水面の調整画面は水面と一緒に出す（シーンのコードは登録に関与しない）
        if (!editorPanel_) {
            editorPanel_ = std::make_unique<WaterEditorPanel>();
        }
        if (ctx.engine) {
            editorPanel_->Initialize(this, *ctx.engine);
        }
#endif

        // 初期フレームでも水面シェーダーの時間が不定にならないよう即時反映する
        if (WaterSurfaceComponent* const waterPlane = waterPlane_.Get()) {
            waterPlane->SetSimulationTime(wave_.GetDrawnModel(*waterPlane).GetTime());
        }

        publishTarget_ = domain;
        if (domain) {
            CaptureSnapshot(*domain, settings, 0.0f);
        }
    }

    void WaterSystem::PostSceneInitialize(SceneContext& ctx)
    {
        if (!ctx.gameObjectManager) {
            return;
        }

        AdoptSceneWaterPlane(ctx);
        appearance_.FindSky(ctx);

        // 保存データの水面に乗り換えたら、その水の設定でスペクトルを作っておく
        if (RenderDomainContext* const domain = ctx.engine ? ctx.engine->GetRenderDomainContext() : nullptr) {
            wave_.ApplyModelSettings(*domain, RefreshSettings().waves);
        }
    }

    void WaterSystem::AdoptSceneWaterPlane(SceneContext& ctx)
    {
        // 保存データで置いた水面があれば、そちらを使ってこの Feature が作った水面は消す
        WaterSurfaceComponent* const ownWaterPlane = waterPlane_.Get();
        if (!ownsWaterPlane_ || !ownWaterPlane) {
            return;
        }

        bool hasSceneWaterPlane = false;
        ctx.gameObjectManager->ForEachComponent<WaterSurfaceComponent>(
            [&](WaterSurfaceComponent& component) {
                if (&component != ownWaterPlane) {
                    hasSceneWaterPlane = true;
                }
            });
        if (!hasSceneWaterPlane) {
            return;
        }

        if (GameObject* const owner = ownWaterPlane->GetOwner()) {
            owner->Destroy();
        }
        waterPlane_.Reset();
        ownsWaterPlane_ = false;
        CollectWaterPlanes(ctx);
    }

    void WaterSystem::CollectWaterPlanes(SceneContext& ctx)
    {
        secondaryWaterPlanes_.clear();
        if (!ctx.gameObjectManager) {
            return;
        }

        // 止めている水面も数える（止めても主の水は入れ替わらない）
        waterPlaneScratch_.clear();
        for (const std::unique_ptr<GameObject>& object : ctx.gameObjectManager->GetAllObjects()) {
            if (!object || object->IsMarkedForDestroy()) {
                continue;
            }
            if (WaterSurfaceComponent* const waterPlane = object->GetComponent<WaterSurfaceComponent>()) {
                waterPlaneScratch_.push_back(waterPlane);
            }
        }

        // 印の付いた水面、無ければ最初の水面を主の水にする
        const auto marked = std::find_if(waterPlaneScratch_.begin(), waterPlaneScratch_.end(),
            [](const WaterSurfaceComponent* waterPlane) { return waterPlane->IsPrimary(); });
        WaterSurfaceComponent* primary = nullptr;
        if (marked != waterPlaneScratch_.end()) {
            primary = *marked;
        } else if (!waterPlaneScratch_.empty()) {
            primary = waterPlaneScratch_.front();
        }
        waterPlane_.Set(primary);

        for (WaterSurfaceComponent* const waterPlane : waterPlaneScratch_) {
            if (waterPlane != primary) {
                secondaryWaterPlanes_.emplace_back(waterPlane);
            }
        }
    }

    void WaterSystem::GatherWaterPlanes(std::vector<WaterSurfaceComponent*>& out) const
    {
        out.clear();
        if (WaterSurfaceComponent* const waterPlane = waterPlane_.Get()) {
            out.push_back(waterPlane);
        }
        for (const ObjectRef<WaterSurfaceComponent>& secondary : secondaryWaterPlanes_) {
            if (WaterSurfaceComponent* const waterPlane = secondary.Get()) {
                out.push_back(waterPlane);
            }
        }
    }

    void WaterSystem::UpdateSecondaryWaterPlanes(
        SceneContext& ctx, RenderDomainContext& domain, const LightManager* lightManager)
    {
        secondarySurfaceStates_.clear();
        for (const ObjectRef<WaterSurfaceComponent>& secondary : secondaryWaterPlanes_) {
            WaterSurfaceComponent* const waterPlane = secondary.Get();
            if (!waterPlane || !IsWaterActive(*waterPlane)) {
                continue;
            }

            const WaterSettings settings = BuildWaterSettings(waterPlane->GetProfile());
            tide_.Update(lightManager, *waterPlane);

            const WaterFrameContext frame{ ctx, domain, *waterPlane, settings };
            wave_.ApplyToSecondary(frame);
            appearance_.ApplySettings(frame);
            foam_.ApplyWithoutFoam(frame);

            WaterFrameBinding binding{};
            appearance_.Bind(frame, binding);
            wave_.Bind(domain, binding);
            ripple_.Bind(domain, binding);
            foam_.BindObjectFoam(domain, binding);
            waterPlane->ApplyFrameBinding(binding);

            CaptureSurface(domain, *waterPlane, secondarySurfaceStates_.emplace_back());
        }
    }

    void WaterSystem::Update(SceneContext& ctx, SceneUpdatePhase phase)
    {
        switch (phase) {
        case SceneUpdatePhase::PreObjectUpdate:
        {
            // 波の時刻を進め、描いているモデルの時刻を水面へ渡す
            GatherWaterPlanes(waterPlaneScratch_);
            wave_.Advance(Time::DeltaTime(), waterPlaneScratch_);
            for (WaterSurfaceComponent* const waterPlane : waterPlaneScratch_) {
                waterPlane->SetSimulationTime(wave_.GetDrawnModel(*waterPlane).GetTime());
            }

            // GPU が済んだ水面の高さの問い合わせを、オブジェクトの更新より前に受け取る
            RenderDomainContext* const domain = ctx.engine ? ctx.engine->GetRenderDomainContext() : nullptr;
            if (WaterHeightQueryManager* const query = domain ? domain->GetWaterHeightQueryManager() : nullptr) {
                query->CollectResults();
            }
            break;
        }
        case SceneUpdatePhase::PostLogic:
        {
            RenderDomainContext* const domain = ctx.engine ? ctx.engine->GetRenderDomainContext() : nullptr;
            if (!domain) {
                break;
            }
            publishTarget_ = domain;
            CollectWaterPlanes(ctx);

            const WaterSettings& settings = RefreshSettings();
            WaterSurfaceComponent* const waterPlane = waterPlane_.Get();
            if (!waterPlane) {
                VertexAnimationParams::SetSwellDirection(std::nullopt);
                CaptureSnapshot(*domain, settings, Time::DeltaTime());
                ripple_.CaptureShore(*domain, snapshot_);
                secondarySurfaceStates_.clear();
                domain->PublishWaterFrame(nullptr, {}, wave_.GetFFTOceanTime());
                break;
            }

            // 潮 → 設定 → 海底の範囲（スナップショットの前に水面の高さ・波のモデル・岸の範囲を決める）
            const LightManager* const lightManager = ctx.engine ? ctx.engine->GetService<LightManager>() : nullptr;
            tide_.Update(lightManager, *waterPlane);

            // 海草はこの水のうねりの向きへ寄せ返す
            VertexAnimationParams::SetSwellDirection(settings.waves.swellEnabled
                ? std::optional<Vector2>(settings.waves.swellDirection) : std::nullopt);

            const WaterFrameContext frame{ ctx, *domain, *waterPlane, settings };
            wave_.ApplySettings(frame);
            const WaterWaveCapabilities waveCapabilities = wave_.GetDrawnModel(*waterPlane).GetCapabilities();
            appearance_.ApplySettings(frame);
            foam_.ApplySettings(frame, waveCapabilities, wave_.GetFFTOceanTime());
            ripple_.Advance(frame, Time::DeltaTime());
            foam_.AdvanceObjectFoam(frame, Time::DeltaTime());
            caustics_.ApplySettings(frame);
            rayTracing_.ApplySettings(frame);
            shore_.UpdateWindow(frame, waveCapabilities);

            CaptureSnapshot(*domain, settings, Time::DeltaTime());
            ripple_.CaptureShore(*domain, snapshot_);

            // 大気散乱の更新後なので、LUT・SH・キューブマップの準備完了はこの時点で確定している
            const WaterFrameBinding binding = BuildFrameBinding(frame);
            waterPlane->ApplyFrameBinding(binding);
            LogFrameDiagnostics(binding);

            UpdateSecondaryWaterPlanes(ctx, *domain, lightManager);
            domain->PublishWaterFrame(&snapshot_, secondarySurfaceStates_, wave_.GetFFTOceanTime());
            break;
        }
        default:
            break;
        }
    }

    void WaterSystem::Finalize([[maybe_unused]] SceneContext& ctx)
    {
#ifdef CORE_EDITOR
        // 調整画面のドロワーが Feature より長生きしないよう、先に登録を外す
        if (editorPanel_) {
            editorPanel_->Shutdown();
        }
#endif

        // 水面オブジェクトは GameObjectManager が所有しているため参照だけ外す
        waterPlane_.Reset();
        secondaryWaterPlanes_.clear();
        waterPlaneScratch_.clear();
        secondarySurfaceStates_.clear();
        appearance_.Reset();
        VertexAnimationParams::SetSwellDirection(std::nullopt);

        // snapshot_ はこの Feature の持ち物なので、受け渡しを取り消さないと次のシーンの描画が消えた実体を読む
        if (publishTarget_) {
            publishTarget_->PublishWaterFrame(nullptr, {}, 0.0f);
            WaterRippleModule::ClearShore(*publishTarget_);
            if (WaterObjectFoam* const objectFoam = publishTarget_->GetWaterObjectFoam()) {
                objectFoam->Stop();
            }
            publishTarget_ = nullptr;
        }
    }

    const WaterWhitecapFoam* WaterSystem::GetWaterWhitecapFoam() const
    {
        return publishTarget_ ? publishTarget_->GetWaterWhitecapFoam() : nullptr;
    }

    WaterSurfaceComponent* WaterSystem::GetWaterPlane() const
    {
        return waterPlane_.Get();
    }

    float WaterSystem::GetWaterHeight() const
    {
        const WaterSurfaceComponent* const waterPlane = waterPlane_.Get();
        return waterPlane ? waterPlane->GetWaterLevel() : 0.0f;
    }

    void WaterSystem::AcquireWaterPlane(SceneContext& ctx)
    {
        if (!ctx.gameObjectManager) {
            return;
        }

        // シーンのコードが既に水面を置いていればそれを採用する（EnvironmentFeature と同じ規約）。
        // 保存データで置いた水面はこの時点ではまだ生まれていないので、PostSceneInitialize で見直す
        if (ctx.gameObjectManager->FindFirstComponent<WaterSurfaceComponent>()) {
            CollectWaterPlanes(ctx);
            return;
        }

        auto owned = std::make_unique<GameObject>();
        owned->SetName("WaterPlane");
        GameObject* const object = ctx.gameObjectManager->AddObject(std::move(owned));
        if (!object) {
            return;
        }
        WaterSurfaceComponent* const waterPlane = object->AddComponent<WaterSurfaceComponent>(
            config_.size, config_.resolution);
        if (!waterPlane) {
            return;
        }
        waterPlane_.Set(waterPlane);
        ownsWaterPlane_ = true;

        if (TransformComponent* const transform = object->GetComponent<TransformComponent>()) {
            transform->SetTranslate(config_.translate);
            transform->SetScale(config_.scale);
        }
        ConfigureDefaultMaterial();
    }

    void WaterSystem::ConfigureDefaultMaterial() const
    {
        WaterSurfaceComponent* const waterPlane = waterPlane_.Get();
        auto* material = (waterPlane && waterPlane->GetModel())
            ? waterPlane->GetModel()->GetMaterial()
            : nullptr;
        if (!material) {
            return;
        }

        // 水面らしい鏡面的な PBR 初期値（Lake プリセットの色と粗さ）
        const WaterPresetData& preset = GetWaterPresetData(WaterPresetType::Lake);
        material->SetColor(preset.baseColor);
        material->SetMetallic(0.0f);
        material->SetRoughness(preset.roughness);
        material->SetLightingEnabled(true);
        material->SetNormalMapEnabled(false);
    }

    const WaterSettings& WaterSystem::RefreshSettings()
    {
        const WaterSurfaceComponent* const waterPlane = waterPlane_.Get();
        settings_ = BuildWaterSettings(waterPlane ? waterPlane->GetProfile() : WaterProfile{});
        return settings_;
    }

    void WaterSystem::CaptureSnapshot(RenderDomainContext& domain, const WaterSettings& settings, float deltaSeconds)
    {
        snapshot_ = {};
        WaterSurfaceComponent* const waterPlane = waterPlane_.Get();
        if (!waterPlane) {
            wetness_.Clear();
            return;
        }

        // 水面が無効なフレームは regionValid=0 の「水なし」にする（RT コースティクスと水中の光を止める）
        if (IsWaterActive(*waterPlane)) {
            CaptureSurface(domain, *waterPlane, snapshot_);
            seaMap_.Capture(domain, settings, wave_.GetDrawnModel(*waterPlane), snapshot_);
            wetness_.Capture(settings, deltaSeconds, snapshot_);
        } else {
            wetness_.Clear();
        }

        // レイトレの水面も、ラスタと同じ岸の細かい格子で描く
        shore_.Capture(*waterPlane, snapshot_);

        // 浜の遡上は岸の細かい格子と海の範囲マップがあるときだけ。波の山の上限へ遡上の分を足す
        if (snapshot_.shoreMeshEnabled != 0 && snapshot_.seaMap.resolution[0] > 0) {
            snapshot_.shoreRunupHeight = settings.shoreRunupHeight;
            if (snapshot_.maxCrestHeight > 0.0f) {
                snapshot_.maxCrestHeight += kShoreRunupMaxHeightScale * snapshot_.shoreRunupHeight;
            }
        }

        // 沖から寄せる波は海の範囲マップ（岸へ着く時刻の場）に沖があるときだけ。高さは 60m より長い波の高さに比例させる。
        // 波の山の上限へ寄せる波と段の分を足す
        const float shoreWaveHeight = (snapshot_.seaMap.resolution[0] > 0 && snapshot_.seaMap.hasOpenSea != 0)
            ? ComputeShoreWaveMeanHeight(settings.shoreWaveHeight, snapshot_.seaMap.cascadeWaveHeights[0]) : 0.0f;
        if (shoreWaveHeight > 0.0f) {
            snapshot_.shoreWaveHeight = shoreWaveHeight;
            if (snapshot_.maxCrestHeight > 0.0f) {
                snapshot_.maxCrestHeight += ComputeShoreWaveMaxCrestHeight(snapshot_.shoreWaveHeight);
                if (snapshot_.shoreRunupHeight > 0.0f) {
                    snapshot_.maxCrestHeight += kShoreWaveBoreMaxHeight;
                }
            }
        }
    }

    void WaterSystem::CaptureSurface(
        RenderDomainContext& domain, const WaterSurfaceComponent& waterPlane, WaterSurfaceData& out) const
    {
        wave_.Capture(domain, waterPlane, out);
        out.maxCrestHeight = wave_.GetDrawnModel(waterPlane).ComputeMaxCrestHeight(domain, out);
        out.tideHeight = waterPlane.GetTideHeight();

        // 水面メッシュのワールド XZ 範囲（コースティクスを水域の外へ漏らさない受光マスク）。
        // メッシュはローカル ±size/2 の正方形で、回転は扱わない
        const float localSize = waterPlane.GetSize();
        if (localSize > 1.0e-4f) {
            const auto& transform = waterPlane.GetTransform();
            out.regionCenterXZ[0] = transform.GetTranslate().x;
            out.regionCenterXZ[1] = transform.GetTranslate().z;
            out.regionHalfExtentXZ[0] = 0.5f * localSize * transform.GetScale().x;
            out.regionHalfExtentXZ[1] = 0.5f * localSize * transform.GetScale().z;
            out.regionValid = 1;
        }
        // 被覆の判定をメッシュと同じ基準にするための頂点の分割数
        out.meshSubdivisions = static_cast<float>(waterPlane.GetResolution());

        // 粗い格子の頂点の変位。同じフレームの WaterShoreMeshDisplacementPass が同じ分割数で書く
        if (WaterShoreMeshDisplacement* const displacement = domain.GetWaterShoreMeshDisplacement();
            displacement && displacement->EnsureCoarseMesh(waterPlane.GetResolution())) {
            out.coarseMeshDisplacementSrvIndex = displacement->GetCoarseSrvHeapIndex();
            out.coarseMeshVertexCount = displacement->GetCoarseVertexCount();
        }

        // RT の水面と高さの問い合わせへ足す波紋
        ripple_.Capture(domain, waterPlane, out);
    }

    WaterFrameBinding WaterSystem::BuildFrameBinding(const WaterFrameContext& frame) const
    {
        WaterFrameBinding binding{};
        appearance_.Bind(frame, binding);
        rayTracing_.Bind(frame.domain, binding);
        shore_.Bind(binding);
        binding.shoreRunupHeight = snapshot_.shoreRunupHeight;
        binding.shoreRunupTime = snapshot_.time;
        binding.shoreWaveHeight = snapshot_.shoreWaveHeight;
        seaMap_.Bind(frame.domain, snapshot_, binding);
        wave_.Bind(frame.domain, binding);
        foam_.Bind(frame.domain, binding);
        ripple_.Bind(frame.domain, binding);
        return binding;
    }

    void WaterSystem::LogFrameDiagnostics(const WaterFrameBinding& binding) const
    {
        WaterSurfaceComponent* const waterPlane = waterPlane_.Get();
        if (!waterPlane || waterPlane->GetFrameConstants().depthFadeDebugEnabled == 0) {
            return;
        }

        static uint32_t sLogCounter = 0u;
        if ((sLogCounter++ % kDiagnosticsLogInterval) != 0u) {
            return;
        }

        const WaterFrameConstants& frameConstants = waterPlane->GetFrameConstants();
        const WaterRenderResources& resources = binding.resources;
        Logger::GetInstance().Infof(
            LogCategory::Graphics,
            LogSubCategory::RenderTarget,
            "WaterSystem: SRV sceneColor=0x{:X} sceneDepth=0x{:X} refraction=0x{:X} reflection=0x{:X} "
            "fftDisp=0x{:X} fftNormal=0x{:X} skyIrradiance=0x{:X} skyEnv=0x{:X} | "
            "flags refl={} ap={} skyAmbient={} skyEnv={} debugMode={} | "
            "clip near={:.3f} far={:.1f} | surface height={:.3f} waves={} time={:.3f} regionValid={} | waveModel={}",
            resources.sceneColorSRV.ptr,
            resources.sceneDepthSRV.ptr,
            resources.refractionColorSRV.ptr,
            resources.reflectionSRV.ptr,
            resources.fftDisplacementSRV.ptr,
            resources.fftNormalSRV.ptr,
            resources.skyIrradianceSRV.ptr,
            resources.skyEnvironmentSRV.ptr,
            frameConstants.reflectionEnabled,
            frameConstants.aerialPerspectiveEnabled,
            frameConstants.skyAmbientEnabled,
            frameConstants.skyEnvReflectionEnabled,
            frameConstants.depthDebugViewMode,
            frameConstants.cameraNearZ,
            frameConstants.cameraFarZ,
            snapshot_.waterHeight,
            snapshot_.activeWaveCount,
            snapshot_.time,
            snapshot_.regionValid,
            static_cast<uint32_t>(waterPlane->GetWaveModel()));
    }
}
