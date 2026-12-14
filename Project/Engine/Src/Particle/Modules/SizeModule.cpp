#include "pch.h"
#include "SizeModule.h"
#include "Particle/Core/Particle.h"
#include "Particle/Core/ParticleLifetimeTable.h"

#ifdef CORE_EDITOR
#include "Editor/ImGui/Widgets/ParticleValueFields.h"
#endif

namespace CoreEngine
{
void SizeModule::UpdateSize(Particle& particle, const ParticleLifetimeTable& table) const
{
    if (!enabled_) {
        return;
    }
    const float t = particle.lifeTime > 0.0f ? MathCore::Saturate(particle.currentTime / particle.lifeTime) : 1.0f;
    particle.transform.scale = particle.initialScale * table.Size(t, particle.seed);
}

#ifdef CORE_EDITOR
bool SizeModule::ShowImGui() {
    UI::Widgets::ParticleValueFieldSpec spec;
    spec.dragSpeed = 0.01f;
    spec.minValue = 0.0f;
    spec.help = "始めの大きさ（メインの「大きさ」）に掛ける倍率。\n曲線の横は寿命（左 = 生まれた時、右 = 消える時）。";
    return UI::Widgets::ParticleValueField("大きさの倍率", data_.size, spec);
}
#endif
}
