#include "pch.h"
#include "Particle/Emitter/CpuEmitter.h"

#include "Camera/Camera.h"
#include "Graphics/Model/Model.h"
#include "Graphics/Model/ModelManager.h"
#include "Graphics/Model/ModelResource.h"
#include "Graphics/Render/DrawViewInfo.h"
#include "Graphics/Render/Particle/BaseParticleRenderer.h"
#include "Graphics/Render/RenderManager.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Particle/Core/ParticleEmitter.h"
#include "Particle/Core/ParticleRenderDataBuilder.h"
#include "Particle/Core/ParticleResourceManager.h"
#include "Particle/Core/ParticleUpdater.h"

#include <algorithm>

#ifdef _DEBUG
#include "Graphics/Render/Line/LineRendererPipeline.h"
#endif

namespace CoreEngine
{
    namespace
    {
        /// @brief 回転と大きさを持たず、平行移動だけの行列か
        bool IsTranslationOnly(const Matrix4x4& m)
        {
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 4; ++c) {
                    const float expected = (r == c) ? 1.0f : 0.0f;
                    if (m.m[r][c] != expected) {
                        return false;
                    }
                }
            }
            return m.m[3][3] == 1.0f;
        }

        /// @brief 行列の Y 軸の向き
        Vector3 UpAxisOf(const Matrix4x4& m)
        {
            return Normalize(Vector3{ m.m[1][0], m.m[1][1], m.m[1][2] });
        }
    }

    CpuEmitter::CpuEmitter()
        : collisionModule_(std::make_unique<CollisionModule>())
        , particleEmitter_(std::make_unique<ParticleEmitter>())
        , particleUpdater_(std::make_unique<ParticleUpdater>())
        , renderDataBuilder_(std::make_unique<ParticleRenderDataBuilder>())
    {
        // インスペクタの最大数の欄をバッファの容量までにする
        mainModule_->SetCapacityLimit(kNumMaxInstance);

        particleEmitter_->Initialize(mainModule_.get(), emissionModule_.get(), shapeModule_.get(),
            velocityModule_.get(), rotationModule_.get());
        particleUpdater_->Initialize(forceModule_.get(), colorModule_.get(), sizeModule_.get(),
            rotationModule_.get(), noiseModule_.get(), collisionModule_.get());
    }

    CpuEmitter::~CpuEmitter() = default;

    bool CpuEmitter::Initialize(const EmitterServices& services)
    {
        if (IsInitialized()) { return true; }
        if (!services.graphics || !services.renderManager) { return false; }

        // 最大数ぶんを先に確保して、粒が増えるたびの確保をなくす
        particles_.reserve(kNumMaxInstance);

        resourceManager_ = std::make_unique<ParticleResourceManager>();
        resourceManager_->Initialize(services.graphics, kNumMaxInstance);

        renderManager_ = services.renderManager;
        models_ = services.models;
        billboardRenderer_ = renderManager_->GetRendererAs<BaseParticleRenderer>(RenderPassType::Particle);
        modelRenderer_ = renderManager_->GetRendererAs<BaseParticleRenderer>(RenderPassType::ModelParticle);

        FinishInitialize();
        LoadModel();
        return true;
    }

    void CpuEmitter::Tick(float deltaTime)
    {
        // メインモジュールが無効なら放出元全体を止める
        if (!mainModule_->IsEnabled()) {
            return;
        }

        // ローカルの空間なら、放出元が動いた分だけ粒も動かす
        Matrix4x4 delta;
        if (ConsumeLocalDelta(delta)) {
            for (Particle& particle : particles_) {
                particle.transform.translate =
                    MathCore::CoordinateTransform::TransformCoord(particle.transform.translate, delta);
                particle.velocity = MathCore::CoordinateTransform::TransformNormal(particle.velocity, delta);
            }
        }

        statistics_.systemRuntime += deltaTime;

        RefreshLifetimeTable();

        const size_t firstNew = particles_.size();
        const uint32_t emitCount = AdvancePlayback(deltaTime);
        if (emissionModule_->IsEnabled() && !eventOnly_) {
            Emit(emitCount);
        }
        const Vector3 emitterPosition = GetEmitterPosition();
        const Vector3 emitterSide = UpAxisOf(GetWorldMatrix());
        if (IsRibbon() && hasLastEmitterPosition_) {
            SpreadAlongMove(firstNew, emitterPosition, emitterSide, deltaTime);
        }
        if (deltaTime > 0.0f) {
            lastEmitterMove_ = hasLastEmitterPosition_ ? emitterPosition - lastEmitterPosition_ : Vector3{ 0.0f, 0.0f, 0.0f };
            lastEmitterPosition_ = emitterPosition;
            lastEmitterSide_ = emitterSide;
            hasLastEmitterPosition_ = true;
        }

        deathEvents_.clear();
        floorHitEvents_.clear();
        ParticleEventSink events;
        events.deaths = recordDeaths_ ? &deathEvents_ : nullptr;
        events.floorHits = recordFloorHits_ ? &floorHitEvents_ : nullptr;
        const uint32_t destroyed = particleUpdater_->UpdateParticles(
            particles_, deltaTime, mainModule_->GetData().gravityModifier, lifetimeTable_,
            velocityModule_->MakeOrbitMotion(GetWorldMatrix()), events);
        statistics_.totalParticlesDestroyed += destroyed;
        statistics_.peakParticleCount = (std::max)(statistics_.peakParticleCount, GetAliveCount());
    }

    void CpuEmitter::Emit(uint32_t count)
    {
        EmitWithMatrix(count, GetWorldMatrix());
    }

    void CpuEmitter::EmitAt(uint32_t count, const Vector3& position, const Vector3& velocity)
    {
        if (count == 0) { return; }

        Matrix4x4 world = GetWorldMatrix();
        world.m[3][0] = position.x;
        world.m[3][1] = position.y;
        world.m[3][2] = position.z;
        const size_t first = particles_.size();
        EmitWithMatrix(count, world);
        for (size_t i = first; i < particles_.size(); ++i) {
            particles_[i].velocity = particles_[i].velocity + velocity;
        }
    }

    void CpuEmitter::EmitWithMatrix(uint32_t count, const Matrix4x4& world)
    {
        if (count == 0) { return; }

        const bool translationOnly = IsTranslationOnly(world);
        const size_t first = particles_.size();
        const Vector3 origin = translationOnly ? world.GetTranslation() : Vector3{ 0.0f, 0.0f, 0.0f };
        statistics_.totalParticlesCreated +=
            particleEmitter_->EmitParticles(count, origin, GetMaxParticleCount(), GetCycleRatio(), particles_);
        if (!translationOnly) {
            PlaceNewParticles(first, world);
        }
        const Vector3 side = UpAxisOf(world);
        for (size_t i = first; i < particles_.size(); ++i) {
            particles_[i].ribbonSide = side;
        }
    }

    void CpuEmitter::SpreadAlongMove(size_t first, const Vector3& position, const Vector3& side, float deltaTime)
    {
        const size_t count = particles_.size() > first ? particles_.size() - first : 0;
        if (count == 0) { return; }

        // 始まりの向きは前の動きと今の動きの真ん中にして、今の位置で終わる 2 次の曲線
        const Vector3 move = position - lastEmitterPosition_;
        const float lastLength = Length(lastEmitterMove_);
        const Vector3 start = lastLength > 1.0e-6f
            ? (move + lastEmitterMove_ * (Length(move) / lastLength)) * 0.5f
            : move;

        for (size_t i = 0; i < count; ++i) {
            Particle& particle = particles_[first + i];
            const float s = static_cast<float>(i + 1) / static_cast<float>(count);
            const Vector3 along = start * s + (move - start) * (s * s);
            particle.transform.translate = particle.transform.translate + along - move;
            particle.ribbonSide = Normalize(MathCore::Lerp(lastEmitterSide_, side, s));
            particle.currentTime += deltaTime * (1.0f - s);
        }
    }

    void CpuEmitter::SetEventRecording(bool deaths, bool floorHits)
    {
        recordDeaths_ = deaths;
        recordFloorHits_ = floorHits;
        if (!deaths) { deathEvents_.clear(); }
        if (!floorHits) { floorHitEvents_.clear(); }
    }

    bool CpuEmitter::IsRibbon() const
    {
        return drawSettings_.renderMode == ParticleRenderMode::Ribbon && !IsModelParticle();
    }

    uint32_t CpuEmitter::GetDrawInstanceCount() const
    {
        if (ribbonDrawn_) {
            return instanceCount_ >= 2 ? instanceCount_ - 1 : 0;
        }
        return instanceCount_;
    }

    void CpuEmitter::PlaceNewParticles(size_t first, const Matrix4x4& world)
    {
        const float scale = GetWorldScale();
        for (size_t i = first; i < particles_.size(); ++i) {
            Particle& particle = particles_[i];
            particle.transform.translate =
                MathCore::CoordinateTransform::TransformCoord(particle.transform.translate, world);
            particle.velocity = MathCore::CoordinateTransform::TransformNormal(particle.velocity, world);
            particle.transform.scale = particle.transform.scale * scale;
            particle.initialScale = particle.initialScale * scale;
        }
    }

    RenderPassType CpuEmitter::GetRenderPassType() const
    {
        return IsModelParticle() ? RenderPassType::ModelParticle : RenderPassType::Particle;
    }

    void CpuEmitter::Draw(const DrawViewInfo& view)
    {
        const Camera* const camera = view.GetCamera();
        if (!camera || !resourceManager_) { return; }

        // モデルの粒は、影（CollectWorldMatrices）と同じくビルボードを使わない
        const bool modelParticle = IsModelParticle();
        ParticleRenderOptions options;
        options.billboard = modelParticle ? BillboardType::None : billboardType_;
        options.velocityStretch = drawSettings_.velocityStretch;
        options.lifetime = &lifetimeTable_;
        if (drawSettings_.sortByDistance && !modelParticle && !IsRibbon()) {
            ParticleRenderDataBuilder::SortFarToNear(particles_,
                ParticleRenderDataBuilder::CameraPositionFromView(camera->GetViewMatrix()), drawOrder_);
            options.order = drawOrder_;
        }
        ParticleForGPU* const instancing = resourceManager_->GetInstancingData();
        ribbonDrawn_ = IsRibbon();
        if (ribbonDrawn_) {
            instanceCount_ = renderDataBuilder_->BuildRibbonData(
                particles_, camera, options, drawSettings_.ribbon, instancing, kNumMaxInstance);
        } else {
            instanceCount_ = renderDataBuilder_->BuildRenderData(particles_, camera, options, instancing, kNumMaxInstance);
        }

        const Vector4 one = { 1.0f, 1.0f, 1.0f, 1.0f };
        if (colorScale_.x != one.x || colorScale_.y != one.y || colorScale_.z != one.z || colorScale_.w != one.w) {
            for (uint32_t i = 0; i < instanceCount_; ++i) {
                instancing[i].color.x *= colorScale_.x;
                instancing[i].color.y *= colorScale_.y;
                instancing[i].color.z *= colorScale_.z;
                instancing[i].color.w *= colorScale_.w;
            }
        }
        resourceManager_->SetInstanceCount(instanceCount_);

#ifdef _DEBUG
        // 放出形状の線を足す
        if (drawShape_ && shapeModule_->IsDebugDrawEnabled() && renderManager_) {
            auto* const pipeline = static_cast<LineRendererPipeline*>(renderManager_->GetRenderer(RenderPassType::Line));
            if (pipeline) {
                shapeModule_->DrawEmitterShape(pipeline, camera, GetEmitterPosition());
            }
        }
#endif

        if (BaseParticleRenderer* const renderer = modelParticle ? modelRenderer_ : billboardRenderer_) {
            renderer->Draw(this);
        }
    }

    void CpuEmitter::Clear()
    {
        particles_.clear();
        instanceCount_ = 0;
        deathEvents_.clear();
        floorHitEvents_.clear();
        hasLastEmitterPosition_ = false;
        lastEmitterMove_ = { 0.0f, 0.0f, 0.0f };
    }

    bool CpuEmitter::IsFinished() const
    {
        return !playback_.IsPlaying() && particles_.empty();
    }

    void CpuEmitter::SetModel(const std::string& modelPath)
    {
        modelAsset_.SetPath(modelPath);
        LoadModel();
    }

    void CpuEmitter::SetModelAsset(const Reflection::AssetRefValue& value)
    {
        if (value == modelAsset_.GetValue()) { return; }
        modelAsset_.SetValue(value);
        LoadModel();
    }

    void CpuEmitter::LoadModel()
    {
        if (!IsInitialized()) { return; }

        model_.reset();
        if (modelAsset_.IsSet() && models_) {
            model_ = models_->CreateStaticModel(modelAsset_.GetPath());
        }
    }

    ModelResource* CpuEmitter::GetModelResource() const
    {
        return model_ ? model_->GetModelResource() : nullptr;
    }

    D3D12_GPU_DESCRIPTOR_HANDLE CpuEmitter::GetInstancingSrvHandleGPU() const
    {
        return resourceManager_ ? resourceManager_->GetSrvHandleGPU() : D3D12_GPU_DESCRIPTOR_HANDLE{};
    }

    uint32_t CpuEmitter::GetMaxParticleCount() const
    {
        return (std::min)(mainModule_->GetData().maxParticles, kNumMaxInstance);
    }

    uint32_t CpuEmitter::CollectWorldMatrices(Matrix4x4* outMatrices, uint32_t maxCount) const
    {
        if (!outMatrices || maxCount == 0 || !IsModelParticle()) {
            return 0;
        }

        // 描画側（ParticleRenderDataBuilder::BuildRenderData）と同じ数で打ち切る
        const uint32_t limit = (std::min)(maxCount, kNumMaxInstance);

        uint32_t count = 0;
        for (const auto& particle : particles_) {
            if (count >= limit) {
                break;
            }
            outMatrices[count] = ParticleRenderDataBuilder::MakeModelParticleWorldMatrix(particle);
            ++count;
        }
        return count;
    }
}
