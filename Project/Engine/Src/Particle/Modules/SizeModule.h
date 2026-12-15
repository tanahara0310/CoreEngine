#pragma once

#include "ParticleModule.h"
#include "Math/MathCore.h"
#include "Particle/Core/ParticleCurve.h"

namespace CoreEngine
{
class ParticleLifetimeTable;

/// @brief 寿命で変わる大きさの設定（SizeModule）
struct ParticleSizeData {
    /// 始めの大きさに掛ける倍率（時間 = 寿命の割合）
    ParticleValue size = ParticleValue::MakeCurve({ { 0.0f, 1.0f }, { 1.0f, 0.0f } });
};

/// @brief 粒の大きさを寿命に合わせて変えるモジュール
/// @details 始めの大きさはメインモジュールが決める。このモジュールはそれに掛ける倍率だけを持つ
class SizeModule : public ParticleModuleT<ParticleSizeData> {
public:
    using SizeData = ParticleSizeData;

    SizeModule() = default;
    ~SizeModule() = default;

    /// @brief 粒の大きさを、寿命の割合で表から引いた倍率で決める
    void UpdateSize(Particle& particle, const ParticleLifetimeTable& table) const;

#ifdef CORE_EDITOR
    /// @brief ImGuiデバッグ表示
    /// @return UIに変更があった場合true
    bool ShowImGui();
#endif
};
}
