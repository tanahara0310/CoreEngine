#include "pch.h"
#include "ColorModule.h"
#include "Particle/Core/Particle.h"
#include "Particle/Core/ParticleLifetimeTable.h"

#ifdef CORE_EDITOR
#include "Editor/ImGui/Widgets/ParticleValueFields.h"
#endif

namespace CoreEngine
{
    void ColorModule::UpdateColor(Particle& particle, const ParticleLifetimeTable& table) const {
        if (!enabled_) {
            return;
        }
        const float t = particle.lifeTime > 0.0f ? MathCore::Saturate(particle.currentTime / particle.lifeTime) : 1.0f;
        const Vector4 tint = table.Color(t, particle.seed);
        particle.color = {
            particle.initialColor.x * tint.x,
            particle.initialColor.y * tint.y,
            particle.initialColor.z * tint.z,
            particle.initialColor.w * tint.w,
        };
    }

#ifdef CORE_EDITOR
    bool ColorModule::ShowImGui() {
        UI::Widgets::ParticleColorFieldSpec spec;
        spec.help = "始めの色（メインの「色」）に掛ける色。\n"
                    "グラデーションの横は寿命（左 = 生まれた時、右 = 消える時）。\n"
                    "アルファを 0 にすると消えていきます。";
        return UI::Widgets::ParticleColorField("寿命の色", data_.color, spec);
    }
#endif
}
