#include "pch.h"
#include "Particle/ParticleSystemComponentBase.h"

#include "GameObject/Component/Core/ComponentService.h"
#include "GameObject/Component/Transform/ITransformSource.h"
#include "GameObject/Component/Transform/TransformComponent.h"
#include "GameObject/GameObject.h"
#include "Graphics/Model/ModelManager.h"
#include "Graphics/Render/RenderManager.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Particle/ParticlePresetManager.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/Logger/Logger.h"

namespace CoreEngine
{
    ParticleSystemComponentBase::ParticleSystemComponentBase(std::unique_ptr<EmitterBase> emitter)
        : emitter_(std::move(emitter))
        , presetManager_(std::make_unique<ParticlePresetManager>())
    {
    }

    ParticleSystemComponentBase::~ParticleSystemComponentBase() = default;

    bool ParticleSystemComponentBase::RequiresComponent(const IComponent& other) const
    {
        return IsAnyOf<ITransformSource>(other);
    }

    GameObject* ParticleSystemComponentBase::EnsureEmitterTransform()
    {
        GameObject* const owner = GetOwner();
        if (!owner) { return nullptr; }

        // 放出位置は兄弟のトランスフォームから取る。無ければ足す
        if (!owner->GetComponent<ITransformSource>()) {
            owner->AddComponent<TransformComponent>();
        }
        return owner;
    }

    void ParticleSystemComponentBase::Awake()
    {
        GameObject* const owner = EnsureEmitterTransform();
        if (!owner) { return; }

        EmitterServices services;
        services.graphics = FindService<GraphicsCore>(*this);
        services.renderManager = FindService<RenderManager>(*this);
        services.models = FindService<ModelManager>(*this);
        if (!services.graphics || !services.renderManager) { return; }

        SyncEmitterTransform();
        if (!emitter_->Initialize(services)) {
            Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Graphics,
                "{}: \"{}\" の粒のバッファを作れませんでした", GetTypeName(), owner->GetName());
        }
    }

    void ParticleSystemComponentBase::Start()
    {
        if (emitter_->GetMainModule().GetData().playOnAwake) {
            Play();
        }
    }

    void ParticleSystemComponentBase::Update()
    {
        SyncEmitterTransform();
        emitter_->Tick(Time::DeltaTime());
    }

    void ParticleSystemComponentBase::Render(const DrawViewInfo& view)
    {
        const GameObject* const owner = GetOwner();
        if (!owner || !owner->IsActive()) { return; }
        emitter_->Draw(view);
    }

    void ParticleSystemComponentBase::SyncEmitterTransform()
    {
        emitter_->SetWorldMatrix(MathCore::Matrix::Translation(GetEmitterPosition()));
    }

    bool ParticleSystemComponentBase::LoadPreset(const std::string& filePath)
    {
        return presetManager_->LoadPreset(emitter_.get(), filePath);
    }

    bool ParticleSystemComponentBase::SavePreset(const std::string& filePath)
    {
        return presetManager_->SavePreset(emitter_.get(), filePath);
    }

    std::string ParticleSystemComponentBase::DescribeDefaultTexture(const void*)
    {
        return "circle.png（既定）";
    }

    Vector3 ParticleSystemComponentBase::GetEmitterPosition() const
    {
        const GameObject* const owner = GetOwner();
        return owner ? owner->GetWorldPosition() : Vector3{ 0.0f, 0.0f, 0.0f };
    }
}
