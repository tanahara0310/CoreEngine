#include "pch.h"
#include "MaterialComponent.h"

#include "GameObject/Component/Core/ComponentFactory.h"
#include "GameObject/Component/Render/MeshRendererComponent.h"
#include "GameObject/GameObject.h"

REFLECT_REGISTER(CoreEngine::MaterialComponent)
COMPONENT_REGISTER(CoreEngine::MaterialComponent)

namespace CoreEngine
{
    bool MaterialComponent::RequiresComponent(const IComponent& other) const
    {
        return IsAnyOf<MeshRendererComponent>(other);
    }

    void MaterialComponent::Start()
    {
        renderer_ = Sibling<MeshRendererComponent>();

        // Start より前（AddComponent 直後）に指定された値をここで反映する
        if (pendingPBR_) {
            SetPBR(pendingPBR_->metallic, pendingPBR_->roughness, pendingPBR_->occlusion);
            pendingPBR_.reset();
        }
        if (pendingColor_) { SetColor(*pendingColor_); pendingColor_.reset(); }
        if (pendingNormalMap_) { SetNormalMapEnabled(*pendingNormalMap_); pendingNormalMap_.reset(); }
        if (pendingLighting_) { SetLightingEnabled(*pendingLighting_); pendingLighting_.reset(); }
        if (pendingEmissive_) {
            const Vector3 emissive = *pendingEmissive_;
            pendingEmissive_.reset();
            SetEmissive({ emissive.x, emissive.y, emissive.z, 1.0f });
        }
        if (pendingDitheringScale_) { SetDitheringScale(*pendingDitheringScale_); pendingDitheringScale_.reset(); }
        if (pendingDithering_) { SetDitheringEnabled(*pendingDithering_); pendingDithering_.reset(); }
        if (pendingVertexAnimation_) { SetVertexAnimation(*pendingVertexAnimation_); pendingVertexAnimation_.reset(); }
        if (pendingVertexAnimStrength_) {
            SetVertexAnimStrength(*pendingVertexAnimStrength_);
            pendingVertexAnimStrength_.reset();
        }
        if (pendingVertexAnimSpeed_) { SetVertexAnimSpeed(*pendingVertexAnimSpeed_); pendingVertexAnimSpeed_.reset(); }
        if (pendingTranslucency_) { SetTranslucency(*pendingTranslucency_); pendingTranslucency_.reset(); }
        if (pendingRayReflection_) { SetRayReflectionEnabled(*pendingRayReflection_); pendingRayReflection_.reset(); }
        if (pendingTwoSided_) { SetTwoSided(*pendingTwoSided_); pendingTwoSided_.reset(); }
        if (pendingReceivesDecals_) { SetReceivesDecals(*pendingReceivesDecals_); pendingReceivesDecals_.reset(); }
        if (pendingReceivesRain_) { SetReceivesRain(*pendingReceivesRain_); pendingReceivesRain_.reset(); }
    }

    bool MaterialComponent::ForEachMaterial(const std::function<void(MaterialInstance*)>& fn) const
    {
        MeshRendererComponent* const renderer = CachedSibling(renderer_);
        Model* model = renderer ? renderer->GetModel() : nullptr;
        if (!model) {
            return false;
        }
        model->ForEachMaterial(fn);
        return true;
    }

    MaterialInstance* MaterialComponent::GetMaterial() const
    {
        MeshRendererComponent* const renderer = CachedSibling(renderer_);
        Model* model = renderer ? renderer->GetModel() : nullptr;
        return model ? model->GetMaterial() : nullptr;
    }

    void MaterialComponent::UpdateBlendModeForAlpha() const
    {
        if (!renderer_) { return; }
        const MaterialInstance* mat = GetMaterial();
        if (!mat) { return; }

        // 加算などを選んでいるときは変えない
        const BlendMode current = renderer_->GetBlendMode();
        if (current != BlendMode::kBlendModeNone && current != BlendMode::kBlendModeNormal) {
            return;
        }

        // α < 1 かつディザリング OFF → アルファブレンドで段階的透明。
        // ディザリング ON なら不透明のままディザに任せる。
        const bool needsAlphaBlend = mat->GetColor().w < 1.0f && !mat->IsDitheringEnabled();
        // 半透明では、薄い所をアルファのしきい値で抜かない。不透明へ戻したら、しきい値をモデルの値に戻す
        if (needsAlphaBlend) {
            ForEachMaterial([](MaterialInstance* material) { material->SetAlphaCutoff(0.0f); });
        } else if (current == BlendMode::kBlendModeNormal) {
            RestoreModelAlphaCutoff();
        }
        renderer_->SetBlendMode(needsAlphaBlend
            ? BlendMode::kBlendModeNormal
            : BlendMode::kBlendModeNone);
    }

    void MaterialComponent::RestoreModelAlphaCutoff() const
    {
        Model* model = renderer_ ? renderer_->GetModel() : nullptr;
        const ModelResource* resource = model ? model->GetModelResource() : nullptr;
        if (!resource) { return; }
        for (size_t i = 0; i < model->GetMaterialCount(); ++i) {
            const MaterialInstance* defaults = resource->GetDefaultMaterial(static_cast<uint32_t>(i));
            MaterialInstance* material = model->GetMaterial(i);
            if (defaults && material) {
                material->SetAlphaCutoff(defaults->GetAlphaCutoff());
            }
        }
    }

    void MaterialComponent::SetPBR(float metallic, float roughness, float occlusionStrength)
    {
        const bool applied = ForEachMaterial([&](MaterialInstance* mat) {
            mat->SetMetallic(metallic);
            mat->SetRoughness(roughness);
            mat->SetOcclusionStrength(occlusionStrength);
            });
        if (!applied) {
            pendingPBR_ = PendingPBR{ metallic, roughness, occlusionStrength };
        }
    }

    void MaterialComponent::SetColor(const Vector4& color)
    {
        const bool applied = ForEachMaterial([&color](MaterialInstance* mat) {
            mat->SetColor(color);
            });
        if (applied) {
            UpdateBlendModeForAlpha();
        } else {
            pendingColor_ = color;
        }
    }

    void MaterialComponent::SetNormalMapEnabled(bool enable)
    {
        if (!ForEachMaterial([enable](MaterialInstance* mat) { mat->SetNormalMapEnabled(enable); })) {
            pendingNormalMap_ = enable;
        }
    }

    void MaterialComponent::SetLightingEnabled(bool enable)
    {
        if (!ForEachMaterial([enable](MaterialInstance* mat) { mat->SetLightingEnabled(enable); })) {
            pendingLighting_ = enable;
        }
    }

    void MaterialComponent::SetMetallic(float value)
    {
        if (!ForEachMaterial([value](MaterialInstance* mat) { mat->SetMetallic(value); })) {
            SetPBR(value, GetRoughness(), GetOcclusionStrength());
        }
    }

    void MaterialComponent::SetRoughness(float value)
    {
        if (!ForEachMaterial([value](MaterialInstance* mat) { mat->SetRoughness(value); })) {
            SetPBR(GetMetallic(), value, GetOcclusionStrength());
        }
    }

    void MaterialComponent::SetOcclusionStrength(float value)
    {
        if (!ForEachMaterial([value](MaterialInstance* mat) { mat->SetOcclusionStrength(value); })) {
            SetPBR(GetMetallic(), GetRoughness(), value);
        }
    }

    void MaterialComponent::SetEmissive(const Vector4& color)
    {
        const Vector3 emissive = { color.x, color.y, color.z };
        if (!ForEachMaterial([&emissive](MaterialInstance* mat) { mat->SetEmissiveFactor(emissive); })) {
            pendingEmissive_ = emissive;
        }
    }

    void MaterialComponent::SetDitheringEnabled(bool enable)
    {
        const bool applied = ForEachMaterial([enable](MaterialInstance* mat) {
            mat->SetDitheringEnabled(enable);
            });
        if (applied) {
            UpdateBlendModeForAlpha();
        } else {
            pendingDithering_ = enable;
        }
    }

    void MaterialComponent::SetDitheringScale(float scale)
    {
        if (!ForEachMaterial([scale](MaterialInstance* mat) { mat->SetDitheringScale(scale); })) {
            pendingDitheringScale_ = scale;
        }
    }

    void MaterialComponent::SetVertexAnimation(VertexAnimationType type)
    {
        if (!ForEachMaterial([type](MaterialInstance* mat) { mat->SetVertexAnimation(type); })) {
            pendingVertexAnimation_ = type;
        }
    }

    void MaterialComponent::SetVertexAnimStrength(float strength)
    {
        if (!ForEachMaterial([strength](MaterialInstance* mat) { mat->SetVertexAnimStrength(strength); })) {
            pendingVertexAnimStrength_ = strength;
        }
    }

    void MaterialComponent::SetVertexAnimSpeed(float speed)
    {
        if (!ForEachMaterial([speed](MaterialInstance* mat) { mat->SetVertexAnimSpeed(speed); })) {
            pendingVertexAnimSpeed_ = speed;
        }
    }

    void MaterialComponent::SetTranslucency(float value)
    {
        if (!ForEachMaterial([value](MaterialInstance* mat) { mat->SetTranslucency(value); })) {
            pendingTranslucency_ = value;
        }
    }

    void MaterialComponent::SetRayReflectionEnabled(bool enable)
    {
        if (!ForEachMaterial([enable](MaterialInstance* mat) { mat->SetRayReflectionEnabled(enable); })) {
            pendingRayReflection_ = enable;
        }
    }

    void MaterialComponent::SetTwoSided(bool enable)
    {
        if (!ForEachMaterial([enable](MaterialInstance* mat) { mat->SetTwoSided(enable); })) {
            pendingTwoSided_ = enable;
        }
    }

    void MaterialComponent::SetReceivesDecals(bool enable)
    {
        if (!ForEachMaterial([enable](MaterialInstance* mat) { mat->SetReceivesDecals(enable); })) {
            pendingReceivesDecals_ = enable;
        }
    }

    void MaterialComponent::SetReceivesRain(bool enable)
    {
        if (!ForEachMaterial([enable](MaterialInstance* mat) { mat->SetReceivesRain(enable); })) {
            pendingReceivesRain_ = enable;
        }
    }

    // ===== 取得 =====
    // 実体（MaterialInstance）が出来るのはメッシュを読み終えた後なので、
    // それまでは Start で流し込む控えを返す。どちらも無ければエンジン既定値

    Vector4 MaterialComponent::GetColor() const
    {
        if (const MaterialInstance* mat = GetMaterial()) { return mat->GetColor(); }
        return pendingColor_.value_or(Vector4{ 1.0f, 1.0f, 1.0f, 1.0f });
    }

    float MaterialComponent::GetMetallic() const
    {
        if (const MaterialInstance* mat = GetMaterial()) { return mat->GetMetallic(); }
        return pendingPBR_ ? pendingPBR_->metallic : 0.0f;
    }

    float MaterialComponent::GetRoughness() const
    {
        if (const MaterialInstance* mat = GetMaterial()) { return mat->GetRoughness(); }
        return pendingPBR_ ? pendingPBR_->roughness : 1.0f;
    }

    float MaterialComponent::GetOcclusionStrength() const
    {
        if (const MaterialInstance* mat = GetMaterial()) { return mat->GetOcclusionStrength(); }
        return pendingPBR_ ? pendingPBR_->occlusion : 1.0f;
    }

    bool MaterialComponent::IsLightingEnabled() const
    {
        if (const MaterialInstance* mat = GetMaterial()) { return mat->IsLightingEnabled(); }
        return pendingLighting_.value_or(true);
    }

    bool MaterialComponent::IsNormalMapEnabled() const
    {
        if (const MaterialInstance* mat = GetMaterial()) { return mat->IsNormalMapEnabled(); }
        return pendingNormalMap_.value_or(false);
    }

    Vector4 MaterialComponent::GetEmissive() const
    {
        const Vector3 emissive = GetMaterial()
            ? GetMaterial()->GetEmissiveFactor()
            : pendingEmissive_.value_or(Vector3{ 0.0f, 0.0f, 0.0f });
        return { emissive.x, emissive.y, emissive.z, 1.0f };
    }

    bool MaterialComponent::IsDitheringEnabled() const
    {
        if (const MaterialInstance* mat = GetMaterial()) { return mat->IsDitheringEnabled(); }
        return pendingDithering_.value_or(true);
    }

    float MaterialComponent::GetDitheringScale() const
    {
        if (const MaterialInstance* mat = GetMaterial()) { return mat->GetDitheringScale(); }
        return pendingDitheringScale_.value_or(1.0f);
    }

    VertexAnimationType MaterialComponent::GetVertexAnimation() const
    {
        if (const MaterialInstance* mat = GetMaterial()) { return mat->GetVertexAnimation(); }
        return pendingVertexAnimation_.value_or(VertexAnimationType::None);
    }

    float MaterialComponent::GetVertexAnimStrength() const
    {
        if (const MaterialInstance* mat = GetMaterial()) { return mat->GetVertexAnimStrength(); }
        return pendingVertexAnimStrength_.value_or(1.0f);
    }

    float MaterialComponent::GetVertexAnimSpeed() const
    {
        if (const MaterialInstance* mat = GetMaterial()) { return mat->GetVertexAnimSpeed(); }
        return pendingVertexAnimSpeed_.value_or(1.0f);
    }

    float MaterialComponent::GetTranslucency() const
    {
        if (const MaterialInstance* mat = GetMaterial()) { return mat->GetTranslucency(); }
        return pendingTranslucency_.value_or(0.0f);
    }

    bool MaterialComponent::IsRayReflectionEnabled() const
    {
        if (const MaterialInstance* mat = GetMaterial()) { return mat->IsRayReflectionEnabled(); }
        return pendingRayReflection_.value_or(false);
    }

    bool MaterialComponent::IsTwoSided() const
    {
        if (const MaterialInstance* mat = GetMaterial()) { return mat->IsTwoSided(); }
        return pendingTwoSided_.value_or(false);
    }

    bool MaterialComponent::ReceivesDecals() const
    {
        if (const MaterialInstance* mat = GetMaterial()) { return mat->ReceivesDecals(); }
        return pendingReceivesDecals_.value_or(true);
    }

    bool MaterialComponent::ReceivesRain() const
    {
        if (const MaterialInstance* mat = GetMaterial()) { return mat->ReceivesRain(); }
        return pendingReceivesRain_.value_or(true);
    }
}
