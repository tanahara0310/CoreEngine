#include "pch.h"
#include "Particle/Vfx/VisualEffectComponent.h"

#include "Audio/AudioSystem.h"
#include "Camera/Shake/CameraShakeEvent.h"
#include "Camera/Shake/CameraShakePresets.h"
#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/Component/Core/ComponentService.h"
#include "GameObject/Component/Transform/ITransformSource.h"
#include "GameObject/Component/Transform/TransformComponent.h"
#include "GameObject/GameObject.h"
#include "Particle/Emitter/CpuEmitter.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/Model/ModelManager.h"
#include "Graphics/Render/RenderManager.h"
#include "Graphics/RHI/GraphicsCore.h"
#include "Math/Curve/KeyCurve.h"
#include "Utility/Event/EventBus.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/Logger/Logger.h"

#include <algorithm>
#include <cmath>

REFLECT_DEFINE_BEGIN(CoreEngine::VisualEffectComponent, "エフェクト")
    REFLECT_ASSET_REF(effect_, "エフェクト")
    REFLECT_PROPERTY(playOnAwake_, "最初から再生", p.tooltip = "読み込んだら再生する")
    REFLECT_ACCESSOR("playRate", "速さの倍率", GetPlayRate, SetPlayRate,
        p.range = Range(0.0f, 4.0f, 0.01f), p.tooltip = "エフェクトの時間の進み方")
    REFLECT_ACCESSOR("colorScale", "色の倍率", GetColorScale, SetColorScale,
        p.type = ::CoreEngine::Reflection::PropertyType::Color, p.tooltip = "全部の粒の色に掛ける")
    REFLECT_ACCESSOR("intensity", "明るさ", GetIntensity, SetIntensity,
        p.range = Range(0.0f, 20.0f, 0.01f), p.tooltip = "色の倍率にさらに掛ける（1 より大きくすると光って見える）")
    REFLECT_ACCESSOR("countScale", "数の倍率", GetCountScale, SetCountScale,
        p.range = Range(0.0f, 4.0f, 0.01f), p.tooltip = "放出の数に掛ける")
    REFLECT_METHOD("Play", "再生", Play)
    REFLECT_METHOD("Stop", "停止", Stop, m.tooltip = "放出を止める。出た粒は寿命まで残す")
    REFLECT_METHOD("Clear", "粒を消す", Clear)
    REFLECT_METHOD("Restart", "最初から", Restart, m.tooltip = "粒を消して先頭から再生する")
    REFLECT_METHOD("IsPlaying", "再生中か", IsPlaying)
    REFLECT_METHOD("IsFinished", "終わったか", IsFinished, m.tooltip = "全部の放出元が止まり、粒が全部消えたか")
    REFLECT_METHOD("Emit", "放出", Emit, m.tooltip = "名前の放出元から、指定した数の粒をすぐに出す")
    REFLECT_METHOD("SetEffect", "エフェクトを指す", SetEffect)
REFLECT_DEFINE_END()
REFLECT_REGISTER(CoreEngine::VisualEffectComponent)
COMPONENT_REGISTER(CoreEngine::VisualEffectComponent)

namespace CoreEngine
{
    VisualEffectComponent::VisualEffectComponent() = default;

    VisualEffectComponent::~VisualEffectComponent() = default;

    bool VisualEffectComponent::RequiresComponent(const IComponent& other) const
    {
        return IsAnyOf<ITransformSource>(other);
    }

    void VisualEffectComponent::Awake()
    {
        GameObject* const owner = GetOwner();
        if (!owner) {
            return;
        }
        if (!owner->GetComponent<ITransformSource>()) {
            owner->AddComponent<TransformComponent>();
        }

        services_.graphics = FindService<GraphicsCore>(*this);
        services_.renderManager = FindService<RenderManager>(*this);
        services_.models = FindService<ModelManager>(*this);
        awake_ = services_.graphics && services_.renderManager;

        LoadFromAsset();
    }

    void VisualEffectComponent::Start()
    {
        if (playOnAwake_) {
            Play();
        }
    }

    void VisualEffectComponent::LateUpdate()
    {
        if (!externalDrive_) {
            Advance(Time::DeltaTime());
        }
    }

    void VisualEffectComponent::Advance(float rawDeltaTime)
    {
        const float deltaTime = rawDeltaTime * playRate_;

        if (playing_) {
            time_ += deltaTime;
            const float duration = document_.duration;
            if (duration > 0.0f && time_ >= duration) {
                if (document_.loop) {
                    // 周期の残りの出来事を起こしてから頭へ戻り、放出元を頭から再生し直す
                    FireDueTrackEvents();
                    time_ = std::fmod(time_, duration);
                    for (Slot& slot : slots_) {
                        slot.started = false;
                    }
                    std::fill(trackFired_.begin(), trackFired_.end(), uint8_t{ 0 });
                } else {
                    // 長さまで来たら放出を止める（出た粒は寿命まで残る）
                    time_ = duration;
                    StartDueEmitters();
                    FireDueTrackEvents();
                    Stop();
                }
            }
            if (playing_) {
                StartDueEmitters();
                FireDueTrackEvents();
            }
        }
        UpdateLights(deltaTime);

        SyncEmitters();
        for (Slot& slot : slots_) {
            slot.emitter->Tick(deltaTime);
        }
        DispatchEvents();
    }

    void VisualEffectComponent::OnDestroy()
    {
        ClearLights();
        slots_.clear();
    }

    void VisualEffectComponent::OnPropertyChanged(const Reflection::PropertyDescriptor& property)
    {
        if (property.type == Reflection::PropertyType::AssetRef) {
            LoadFromAsset();
            if (playOnAwake_ && awake_) {
                Play();
            }
        }
    }

    // ===== 描画 =====

    void VisualEffectComponent::Render(const DrawViewInfo& view)
    {
        const GameObject* const owner = GetOwner();
        if (!owner || !owner->IsActive()) {
            return;
        }
        for (Slot& slot : slots_) {
            slot.emitter->Draw(view);
        }
    }

    uint32_t VisualEffectComponent::GetRenderItemCount() const
    {
        return static_cast<uint32_t>(slots_.size());
    }

    void VisualEffectComponent::DescribeRenderItem(uint32_t index, RenderItem& item) const
    {
        if (index >= slots_.size()) {
            return;
        }
        const EmitterBase& emitter = *slots_[index].emitter;
        item.passType = emitter.GetRenderPassType();
        item.blendMode = emitter.GetBlendMode();
        item.receivesLight = emitter.GetDrawSettings().receiveLight;
        item.sortPosition = emitter.GetEmitterPosition();
        // 板ポリの粒は CPU と GPU を同じ優先度にして、エフェクトの中でも奥行きで並べる
        if (item.passType == RenderPassType::Particle || item.passType == RenderPassType::GpuParticle) {
            item.sortPassType = RenderPassType::Particle;
        }
    }

    void VisualEffectComponent::RenderItemAt(const DrawViewInfo& view, uint32_t index)
    {
        const GameObject* const owner = GetOwner();
        if (!owner || !owner->IsActive() || index >= slots_.size()) {
            return;
        }
        slots_[index].emitter->Draw(view);
    }

    // ===== エフェクト =====

    void VisualEffectComponent::SetEffect(const std::string& path)
    {
        effect_.SetPath(path);
        LoadFromAsset();
        if (playOnAwake_ && awake_) {
            Play();
        }
    }

    void VisualEffectComponent::ReloadEffect()
    {
        const bool wasPlaying = playing_;
        LoadFromAsset();
        if ((wasPlaying || playOnAwake_) && awake_) {
            Play();
        }
    }

    void VisualEffectComponent::SetDocument(const VisualEffectDocument& document)
    {
        document_ = document;
        RebuildEmitters();
    }

    bool VisualEffectComponent::UpdateDocument(const VisualEffectDocument& next)
    {
        std::vector<size_t> enabled;
        for (size_t index = 0; index < next.emitters.size(); ++index) {
            if (next.emitters[index].enabled) {
                enabled.push_back(index);
            }
        }

        // 放出元の並び・計算の所・テクスチャ・モデルが違えば作り直す
        bool sameShape = enabled.size() == slots_.size();
        for (size_t k = 0; sameShape && k < enabled.size(); ++k) {
            const VisualEffectEmitterDesc& desc = next.emitters[enabled[k]];
            const EmitterBase& emitter = *slots_[k].emitter;
            sameShape = desc.backend == emitter.GetBackend() && desc.texture == emitter.GetTextureAsset();
            if (sameShape && desc.backend == ParticleBackend::CPU) {
                sameShape = desc.model == static_cast<const CpuEmitter&>(emitter).GetModelAsset();
            }
        }
        if (!sameShape) {
            SetDocument(next);
            return false;
        }

        for (size_t k = 0; k < enabled.size(); ++k) {
            const VisualEffectEmitterDesc& desc = next.emitters[enabled[k]];
            Slot& slot = slots_[k];
            if (desc.modules != slot.modules) {
                slot.emitter->LoadModulesFromJson(desc.modules);
                slot.modules = desc.modules;
            }
            slot.emitter->SetBlendMode(desc.blendMode);
            slot.emitter->SetBillboardType(desc.billboard);
            slot.emitter->SetDrawSettings(desc.draw);
            if (!(desc.material == slot.emitter->GetMaterialAsset())) {
                slot.emitter->SetMaterialAsset(desc.material);
            }
            slot.name = desc.name;
            slot.offset = desc.MakeOffsetMatrix();
            slot.descIndex = enabled[k];
            if (slot.started && time_ < desc.start) {
                slot.emitter->Stop();
                slot.started = false;
            }
            slot.start = desc.start;
        }
        document_ = next;
        SyncTrackFlags();
        ResolveEvents();
        SyncEmitters();
        return true;
    }

    void VisualEffectComponent::LoadFromAsset()
    {
        document_ = {};
        if (effect_.IsSet()) {
            const std::string path = effect_.GetPath();
            if (!VisualEffectDocument::LoadFile(path, document_)) {
                const GameObject* const owner = GetOwner();
                Logger::GetInstance().Logf(LogLevel::Warn, LogCategory::Graphics,
                    "エフェクト: \"{}\" のファイルを読めません: {}", owner ? owner->GetName() : std::string(), path);
                document_ = {};
            }
        }
        RebuildEmitters();
    }

    void VisualEffectComponent::RebuildEmitters()
    {
        slots_.clear();
        playing_ = false;
        time_ = 0.0f;
        ClearLights();
        trackFired_.assign(document_.track.size(), uint8_t{ 0 });

        for (const VisualEffectEmitterDesc& desc : document_.emitters) {
            if (!desc.enabled) {
                continue;
            }
            Slot slot;
            slot.emitter = CreateEmitter(desc);
            slot.name = desc.name;
            slot.offset = desc.MakeOffsetMatrix();
            slot.start = desc.start;
            slot.descIndex = static_cast<size_t>(&desc - document_.emitters.data());
            slot.modules = desc.modules;
            slots_.push_back(std::move(slot));
        }
        ResolveEvents();

        if (!awake_) {
            return;
        }
        SyncEmitters();
        for (Slot& slot : slots_) {
            if (!slot.emitter->Initialize(services_)) {
                const GameObject* const owner = GetOwner();
                Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Graphics,
                    "エフェクト: \"{}\" の放出元 \"{}\" のバッファを作れませんでした",
                    owner ? owner->GetName() : std::string(), slot.name);
            }
        }
    }

    Matrix4x4 VisualEffectComponent::GetOwnerWorldMatrix() const
    {
        const GameObject* const owner = GetOwner();
        const Matrix4x4* const world = owner ? owner->FindWorldMatrix() : nullptr;
        return world ? *world : MathCore::Matrix::Identity();
    }

    void VisualEffectComponent::SyncEmitters()
    {
        const Matrix4x4 world = GetOwnerWorldMatrix();
        const Vector4 color = {
            colorScale_.x * intensity_, colorScale_.y * intensity_, colorScale_.z * intensity_, colorScale_.w };
        for (Slot& slot : slots_) {
            slot.emitter->SetWorldMatrix(slot.offset * world);
            slot.emitter->SetColorScale(color);
            slot.emitter->SetCountScale(countScale_);
        }
    }

    void VisualEffectComponent::StartDueEmitters()
    {
        for (Slot& slot : slots_) {
            if (!slot.started && time_ >= slot.start) {
                slot.emitter->Play();
                slot.started = true;
            }
        }
    }

    void VisualEffectComponent::ResolveEvents()
    {
        for (size_t index = 0; index < slots_.size(); ++index) {
            Slot& slot = slots_[index];
            slot.events.clear();
            if (slot.emitter->GetBackend() != ParticleBackend::CPU || slot.descIndex >= document_.emitters.size()) {
                continue;
            }
            const VisualEffectEmitterDesc& desc = document_.emitters[slot.descIndex];
            auto& source = static_cast<CpuEmitter&>(*slot.emitter);
            source.SetEventOnly(desc.eventOnly);

            bool deaths = false;
            bool floorHits = false;
            for (const ParticleEventDesc& event : desc.events) {
                if (event.count == 0) {
                    continue;
                }
                for (size_t target = 0; target < slots_.size(); ++target) {
                    if (target == index || slots_[target].name != event.emitter
                        || slots_[target].emitter->GetBackend() != ParticleBackend::CPU) {
                        continue;
                    }
                    slot.events.push_back({ event.on, target, event.count, event.inheritVelocity });
                    deaths |= event.on == ParticleEventTrigger::Death;
                    floorHits |= event.on == ParticleEventTrigger::FloorHit;
                    break;
                }
            }
            source.SetEventRecording(deaths, floorHits);
        }
    }

    void VisualEffectComponent::DispatchEvents()
    {
        for (const Slot& slot : slots_) {
            if (slot.events.empty()) {
                continue;
            }
            const auto& source = static_cast<const CpuEmitter&>(*slot.emitter);
            for (const SlotEvent& event : slot.events) {
                const uint32_t count = static_cast<uint32_t>(std::lround(static_cast<float>(event.count) * countScale_));
                if (count == 0) {
                    continue;
                }
                auto& target = static_cast<CpuEmitter&>(*slots_[event.target].emitter);
                const std::vector<ParticleEventRecord>& records = event.on == ParticleEventTrigger::Death
                    ? source.GetDeathEvents() : source.GetFloorHitEvents();
                for (const ParticleEventRecord& record : records) {
                    target.EmitAt(count, record.position, record.velocity * event.inheritVelocity);
                }
            }
        }
    }

    // ===== 再生 =====

    void VisualEffectComponent::Play()
    {
        playing_ = true;
        time_ = 0.0f;
        trackFired_.assign(document_.track.size(), uint8_t{ 0 });
        for (Slot& slot : slots_) {
            slot.started = false;
            slot.emitter->Stop();
        }
        SyncEmitters();
        StartDueEmitters();
    }

    void VisualEffectComponent::Stop()
    {
        playing_ = false;
        for (Slot& slot : slots_) {
            slot.emitter->Stop();
        }
    }

    void VisualEffectComponent::Clear()
    {
        for (Slot& slot : slots_) {
            slot.emitter->Clear();
        }
        ClearLights();
    }

    void VisualEffectComponent::Restart()
    {
        Clear();
        Play();
    }

    bool VisualEffectComponent::IsFinished() const
    {
        if (playing_ || !lights_.empty()) {
            return false;
        }
        return std::all_of(slots_.begin(), slots_.end(),
            [](const Slot& slot) { return slot.emitter->IsFinished(); });
    }

    // ===== 時間軸の出来事 =====

    void VisualEffectComponent::FireDueTrackEvents()
    {
        trackFired_.resize(document_.track.size(), uint8_t{ 0 });
        for (size_t index = 0; index < document_.track.size(); ++index) {
            if (!trackFired_[index] && document_.track[index].time <= time_) {
                trackFired_[index] = 1;
                FireTrackEvent(document_.track[index]);
            }
        }
    }

    void VisualEffectComponent::PreloadSounds()
    {
        if (!audio_) {
            audio_ = FindService<AudioSystem>(*this);
        }
        if (!audio_) {
            return;
        }
        for (const VisualEffectTrackEvent& event : document_.track) {
            AssetRef<AudioAsset> clip;
            clip.SetValue(event.clip);
            if (event.type == VisualEffectTrackType::Sound && clip.IsSet()) {
                audio_->LoadClip(clip.GetPath());
            }
        }
    }

    void VisualEffectComponent::FireTrackEvent(const VisualEffectTrackEvent& event)
    {
        const Matrix4x4 world = GetOwnerWorldMatrix();
        const Vector3 origin = { world.m[3][0], world.m[3][1], world.m[3][2] };

        switch (event.type) {
        case VisualEffectTrackType::Sound: {
            if (!audio_) {
                audio_ = FindService<AudioSystem>(*this);
            }
            AssetRef<AudioAsset> clip;
            clip.SetValue(event.clip);
            if (!audio_ || !clip.IsSet()) {
                break;
            }
            PlayParams params;
            params.volume = event.volume;
            params.pitch = event.pitch;
            audio_->PlayOneShotAt(clip.GetPath(), origin, params, event.minDistance, event.maxDistance);
            break;
        }
        case VisualEffectTrackType::Shake: {
            if (event.strength <= 0.0f) {
                break;
            }
            CameraShakeParams params = CameraShakePresets::Explosion();
            params.positionAmplitude = params.positionAmplitude * event.strength;
            params.rotationAmplitude = params.rotationAmplitude * event.strength;
            params.fovAmplitude *= event.strength;
            params.duration = event.duration;
            params.outerRadius = (std::max)(event.radius, 0.01f);
            params.innerRadius = (std::min)(params.innerRadius, params.outerRadius * 0.5f);
            EventBus::GetInstance().Publish(CameraShakeEvent::At(params, origin));
            break;
        }
        case VisualEffectTrackType::Light: {
            if (!lightManager_) {
                lightManager_ = FindService<LightManager>(*this);
            }
            // ライトの数が上限なら灯さない
            if (!lightManager_ || !lightManager_->HasRoomFor(LightType::Point)) {
                break;
            }
            const LightHandle handle = lightManager_->CreateLight(LightType::Point, "エフェクトの光");
            if (!handle.IsValid()) {
                break;
            }
            lights_.push_back({ handle, event, 0.0f });
            ApplyLight(lights_.back());
            break;
        }
        }
    }

    void VisualEffectComponent::UpdateLights(float deltaTime)
    {
        if (lights_.empty()) {
            return;
        }
        for (ActiveLight& light : lights_) {
            light.age += deltaTime;
        }
        std::erase_if(lights_, [this](const ActiveLight& light) {
            if (light.age < light.event.duration) {
                return false;
            }
            if (lightManager_) {
                lightManager_->DestroyLight(light.handle);
            }
            return true;
        });
        for (const ActiveLight& light : lights_) {
            ApplyLight(light);
        }
    }

    void VisualEffectComponent::ApplyLight(const ActiveLight& light)
    {
        if (!lightManager_) {
            return;
        }
        const VisualEffectTrackEvent& event = light.event;
        const float ratio = std::clamp(light.age / (std::max)(event.duration, 0.0001f), 0.0f, 1.0f);
        const float scale = (std::max)(KeyCurve::Evaluate(event.curve.data(), event.curve.size(), ratio), 0.0f);

        Light values;
        LightManager::SetupDefaults(values, LightType::Point);
        values.color = event.color;
        values.intensity = event.intensity * scale;
        values.range = event.range;
        values.position = MathCore::CoordinateTransform::TransformCoord(event.offset, GetOwnerWorldMatrix());
        values.castShadows = false;
        lightManager_->UpdateLight(light.handle, values);
    }

    void VisualEffectComponent::ClearLights()
    {
        if (lightManager_) {
            for (const ActiveLight& light : lights_) {
                lightManager_->DestroyLight(light.handle);
            }
        }
        lights_.clear();
    }

    void VisualEffectComponent::SyncTrackFlags()
    {
        trackFired_.resize(document_.track.size(), uint8_t{ 0 });
        for (size_t index = 0; index < document_.track.size(); ++index) {
            trackFired_[index] = document_.track[index].time < time_ ? uint8_t{ 1 } : uint8_t{ 0 };
        }
    }

    void VisualEffectComponent::Emit(const std::string& emitterName, int count)
    {
        if (count <= 0) {
            return;
        }
        SyncEmitters();
        for (Slot& slot : slots_) {
            if (slot.name == emitterName) {
                slot.emitter->Emit(static_cast<uint32_t>(count));
            }
        }
    }

    EmitterBase* VisualEffectComponent::GetEmitter(size_t index)
    {
        return index < slots_.size() ? slots_[index].emitter.get() : nullptr;
    }

    const std::string& VisualEffectComponent::GetEmitterName(size_t index) const
    {
        static const std::string kEmpty;
        return index < slots_.size() ? slots_[index].name : kEmpty;
    }

    EmitterBase* VisualEffectComponent::FindEmitterOfDesc(size_t descIndex)
    {
        for (Slot& slot : slots_) {
            if (slot.descIndex == descIndex) {
                return slot.emitter.get();
            }
        }
        return nullptr;
    }

    void VisualEffectComponent::MarkModulesApplied(size_t descIndex, const json& modules)
    {
        for (Slot& slot : slots_) {
            if (slot.descIndex == descIndex) {
                slot.modules = modules;
            }
        }
    }
}
