#include "pch.h"
#include "GameObject/Component/Light/LightComponent.h"

#include "EngineSystem/EngineSystem.h"
#include "GameObject/GameObject.h"
#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/Component/Core/ComponentService.h"
#include "GameObject/Component/Transform/TransformComponent.h"
#include "Graphics/Light/LightManager.h"
#include "Graphics/Light/LightPhotometry.h"

REFLECT_REGISTER(CoreEngine::LightComponent)
COMPONENT_REGISTER(CoreEngine::LightComponent)

namespace CoreEngine
{
    std::vector<LightComponent*> LightComponent::instances_;

    LightComponent::LightComponent()
        : LightComponent(LightType::Point)
    {
    }

    LightComponent::LightComponent(LightType type)
    {
        // 足した直後から見える値にする（種類ごとの既定は LightManager が単一情報源）
        LightManager::SetupDefaults(light_, type);
    }

    void LightComponent::UpgradeSavedParameters(uint32_t fromVersion, uint32_t toVersion, json& parameters)
    {
        (void)fromVersion;
        if (toVersion != 2) {
            return;
        }
        auto readFloat = [&](const char* key) {
            const auto found = parameters.find(key);
            return (found != parameters.end() && found->is_number()) ? found->get<float>() : 0.0f;
        };
        auto readBool = [&](const char* key) {
            const auto found = parameters.find(key);
            return found != parameters.end() && found->is_boolean() && found->get<bool>();
        };

        const float skyLuminance = readFloat("atmosphereIntensity");
        parameters.erase("atmosphereIntensity");
        const bool atmosphereBody = readBool("isAtmosphereSun") || readBool("isAtmosphereMoon");

        if (atmosphereBody && skyLuminance > 0.0f) {
            // 空を別の値で照らしていた太陽・月：照度はそのまま使い、標準の空の明るさとの比を倍率にする
            const float standardSky = readFloat("intensity") * LightUnits::kLegacySkyUnitsPerLux;
            parameters["skyScale"] = (standardSky > 0.0f) ? skyLuminance / standardSky : 1.0f;
            return;
        }

        // ほかのライト：画面の明るさが同じになる強さへ直す
        if (const auto intensity = parameters.find("intensity"); intensity != parameters.end() && intensity->is_number()) {
            *intensity = LightUnits::FromLegacyIntensity(intensity->get<float>());
        }
        parameters["skyScale"] = 1.0f;
    }

    LightComponent::~LightComponent()
    {
        std::erase(instances_, this);
        if (LightManager* const manager = ResolveManager()) {
            manager->DestroyLight(handle_);
        }
    }

    void LightComponent::Awake()
    {
        LightManager* const manager = ResolveManager();
        if (!manager) {
            return;
        }

        GameObject* const owner = GetOwner();
        ownerName_ = owner ? owner->GetName() : std::string{};

        // 位置はオブジェクトが持つ（ギズモで動かせて、保存データにも残る）
        if (owner) {
            owner->GetOrAddComponent<TransformComponent>();
        }

        // 生成時に種類ごとの既定が入るが、直後の同期でこちらの値へ上書きする
        isAwake_ = true;
        if (CreateInstance(*manager)) {
            SyncWithManager();
        }
    }

    bool LightComponent::CreateInstance(LightManager& manager)
    {
        const LightHandle handle = manager.CreateLight(light_.type, ownerName_);
        if (!manager.GetLight(handle)) {
            return false;
        }
        if (!handle_.IsValid()) {
            instances_.push_back(this);
        }
        handle_ = handle;
        return true;
    }

    void LightComponent::OnEnable()
    {
        SyncWithManager();
    }

    void LightComponent::OnDisable()
    {
        SyncWithManager();
    }

    void LightComponent::SyncWithManager()
    {
        LightManager* const manager = ResolveManager();
        if (!manager || !isAwake_) {
            return;
        }
        if (!manager->GetLight(handle_) && (!manager->HasRoomFor(light_.type) || !CreateInstance(*manager))) {
            return;
        }
        const Light* const live = manager->GetLight(handle_);

        // 種類は LightManager を通して変える。断られたら実体の種類へ戻す
        if (light_.type != live->type && !manager->ChangeType(handle_, light_.type)) {
            light_.type = live->type;
        }

        ResolveEmission(*manager);

        GameObject* const owner = GetOwner();
        light_.right = {};
        if (alignToRotation_ && owner && !light_.isAtmosphereSun && !light_.isAtmosphereMoon) {
            Vector3 up;
            owner->GetWorldAxes(light_.right, up, light_.direction);
        }

        // 位置・有効・名前はオブジェクト側が持つ
        Light values = light_;
        values.enabled = IsActiveAndEnabled();
        if (owner) {
            values.position = owner->GetWorldPosition();
            if (owner->GetName() != ownerName_) {
                ownerName_ = owner->GetName();
                manager->SetLightName(handle_, ownerName_);
            }
        }
        manager->UpdateLight(handle_, std::move(values));
    }

    void LightComponent::ResolveEmission(LightManager& manager)
    {
        if (const Reflection::AssetRefValue profile = profile_.GetValue(); !(profile == resolvedProfile_)) {
            resolvedProfile_ = profile;
            light_.profileId = manager.GetEmissions().FindOrLoadProfile(profile_.GetPath());
        }
        if (const Reflection::AssetRefValue picture = picture_.GetValue(); !(picture == resolvedPicture_)) {
            resolvedPicture_ = picture;
            light_.pictureId = manager.GetEmissions().FindOrLoadPicture(picture_.GetPath());
        }
    }

    void LightComponent::SetIntensityUnit(LightIntensityUnit unit)
    {
        light_.intensityUnit = unit;
    }

    void LightComponent::SetIntensity(float intensity)
    {
        light_.intensity = intensity;
        previousUnit_ = light_.intensityUnit;
    }

    void LightComponent::OnPropertyChanged(const Reflection::PropertyDescriptor& property)
    {
        if (property.name != "intensityUnit" || previousUnit_ == light_.intensityUnit) {
            return;
        }
        const LightManager* const manager = ResolveManager();
        const LightProfile* const profile =
            manager && light_.type != LightType::Area ? manager->GetEmissions().GetProfile(light_.profileId) : nullptr;
        light_.intensity *= LightPhotometry::ToStandardUnit(light_, previousUnit_, profile)
            / LightPhotometry::ToStandardUnit(light_, light_.intensityUnit, profile);
        previousUnit_ = light_.intensityUnit;
    }

    bool LightComponent::IsLocal(const void* instance)
    {
        return static_cast<const LightComponent*>(instance)->light_.type != LightType::Directional;
    }

    bool LightComponent::IsPointOrSpot(const void* instance)
    {
        return IsLocal(instance) && !IsArea(instance);
    }

    bool LightComponent::IsSpot(const void* instance)
    {
        return static_cast<const LightComponent*>(instance)->light_.type == LightType::Spot;
    }

    bool LightComponent::IsArea(const void* instance)
    {
        return static_cast<const LightComponent*>(instance)->light_.type == LightType::Area;
    }

    bool LightComponent::UsesTemperature(const void* instance)
    {
        return static_cast<const LightComponent*>(instance)->light_.useTemperature;
    }

    bool LightComponent::UsesOwnDirection(const void* instance)
    {
        return !static_cast<const LightComponent*>(instance)->alignToRotation_;
    }

    Vector4 LightComponent::GetColor() const
    {
        return { light_.color.x, light_.color.y, light_.color.z, 1.0f };
    }

    void LightComponent::SetColor(const Vector4& color)
    {
        light_.color = { color.x, color.y, color.z };
    }

    const Light* LightComponent::GetLight() const
    {
        const LightManager* const manager = ResolveManager();
        return manager ? manager->GetLight(handle_) : nullptr;
    }

    LightComponent* LightComponent::Find(LightHandle handle)
    {
        if (!handle.IsValid()) {
            return nullptr;
        }
        for (LightComponent* const component : instances_) {
            if (component->handle_ == handle) {
                return component;
            }
        }
        return nullptr;
    }

    LightManager* LightComponent::ResolveManager() const
    {
        if (lightManager_) {
            return lightManager_;
        }
        lightManager_ = FindService<LightManager>(*this);
        return lightManager_;
    }
}
