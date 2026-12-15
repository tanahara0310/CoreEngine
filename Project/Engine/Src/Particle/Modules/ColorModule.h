#pragma once

#include "ParticleModule.h"
#include "Math/MathCore.h"
#include "Particle/Core/ParticleCurve.h"

namespace CoreEngine
{
class ParticleLifetimeTable;

/// @brief 寿命で変わる色の設定（ColorModule）
struct ParticleColorData {
    /// 始めの色に掛ける色（時間 = 寿命の割合）
    ParticleColorValue color = ParticleColorValue::MakeGradient(
        ParticleGradient::MakeTwoColors({ 1.0f, 1.0f, 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 0.0f }));
};

/// @brief 粒の色を寿命に合わせて変えるモジュール
/// @details 始めの色はメインモジュールが決める。このモジュールはそれに掛ける色だけを持つ
class ColorModule : public ParticleModuleT<ParticleColorData> {
public:
    using ColorOverLifetime = ParticleColorData;

    ColorModule() = default;
    ~ColorModule() = default;

    /// @brief 粒の色を、寿命の割合で表から引いた色で決める
    void UpdateColor(Particle& particle, const ParticleLifetimeTable& table) const;

#ifdef CORE_EDITOR
    /// @brief ImGuiデバッグ表示
    /// @return UIに変更があった場合true
    bool ShowImGui();
#endif
};
}
