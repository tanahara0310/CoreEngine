#pragma once

#include "ParticleModule.h"
#include "Math/MathCore.h"
#include "Particle/Core/ParticleCurve.h"

#include <vector>

namespace CoreEngine
{
/// @brief 一度にまとめて出すバースト 1 つ
struct ParticleBurst {
    float time = 0.0f;       // 周期の中で最初に出す時刻（秒）
    uint32_t count = 10;     // 一度に出す数
    uint32_t cycles = 1;     // 出す回数（1 なら 1 回だけ）
    float interval = 0.1f;   // 2 回目からの間隔（秒）
};

/// @brief 放出データ（EmissionModule）
struct ParticleEmissionData {
    ParticleValue rateOverTime = ParticleValue::MakeConstant(10.0f);  // 1 秒に出す数（時間 = 放出元の周期の割合）
    std::vector<ParticleBurst> bursts;   // 周期ごとに出すバースト
};

/// @brief パーティクル放出モジュール（Unity Emission Module相当）
/// 放出レートとバーストの設定（時間を進めて出す数を決めるのは EmitterPlayback）
class EmissionModule : public ParticleModuleT<ParticleEmissionData> {
public:
    using EmissionData = ParticleEmissionData;
    using Burst = ParticleBurst;

    EmissionModule();
    ~EmissionModule() = default;

#ifdef CORE_EDITOR
    /// @brief ImGuiデバッグ表示
    /// @return UIに変更があった場合true
    bool ShowImGui();
#endif
};
}
