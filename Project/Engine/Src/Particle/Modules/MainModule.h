#pragma once

#include "ParticleModule.h"
#include "Math/MathCore.h"
#include "Particle/Core/ParticleCurve.h"

namespace CoreEngine
{
/// @brief シミュレーション空間（MainModule）
enum class ParticleSimulationSpace {
    Local,  // ローカル空間（エミッターに追従）
    World   // ワールド空間（エミッターから独立）
};

struct Particle;

/// @brief 放出元の時間で決めた始めの値の範囲（粒ごとに、粒の乱数でこの間の値を選ぶ）
struct ParticleStartRange {
    float lifetimeMin = 1.0f;
    float lifetimeMax = 1.0f;
    float speedMin = 0.0f;
    float speedMax = 0.0f;
    Vector3 sizeMin = { 1.0f, 1.0f, 1.0f };
    Vector3 sizeMax = { 1.0f, 1.0f, 1.0f };
    bool size3D = false;       ///< 軸ごとに別の乱数で選ぶ
    Vector4 colorMin = { 1.0f, 1.0f, 1.0f, 1.0f };
    Vector4 colorMax = { 1.0f, 1.0f, 1.0f, 1.0f };
    float colorJitter = 0.0f;  ///< 色のチャンネルごとのばらつき
};

/// @brief メインモジュールのデータ
struct ParticleMainData {
    // ===== システム設定 =====
    float duration = 5.0f;   // 持続時間（秒）
    bool looping = true;// ループするか
    bool playOnAwake = true; // 開始時に自動再生するか
    uint32_t maxParticles = 1000;       // 最大パーティクル数
    ParticleSimulationSpace simulationSpace = ParticleSimulationSpace::World;  // シミュレーション空間

    // ===== パーティクルの初期設定（Start～） =====

    // 寿命（時間 = 放出元の周期の割合）
    ParticleValue startLifetime = ParticleValue::MakeConstant(1.0f);  // 始めの寿命（秒）

    // 速さ（時間 = 放出元の周期の割合）
    ParticleValue startSpeed = ParticleValue::MakeConstant(5.0f);     // 始めの速さ

    // 大きさ（時間 = 放出元の周期の割合）
    ParticleValue startSize = ParticleValue::MakeConstant(1.0f);      // 始めの大きさ（軸ごとのときは X）
    bool startSize3D = false;                                          // 軸ごとに決めるか
    ParticleValue startSizeY = ParticleValue::MakeConstant(1.0f);     // 軸ごとのときの Y
    ParticleValue startSizeZ = ParticleValue::MakeConstant(1.0f);     // 軸ごとのときの Z

    // 回転
    Vector3 startRotation = { 0.0f, 0.0f, 0.0f };  // 初期回転（度数）
    float startRotationRandomness = 0.0f;  // 回転のランダム性（0.0～1.0）

    // 色（時間 = 放出元の周期の割合）
    ParticleColorValue startColor = ParticleColorValue::MakeColor({ 1.0f, 1.0f, 1.0f, 1.0f });  // 始めの色
    float startColorRandomness = 0.0f;  // 色のチャンネルごとのばらつき（0.0～1.0）

    // ===== スケーリング設定 =====
    float gravityModifier = 0.0f;   // 重力の影響度（削除予定：ForceModuleに移行）
};

/// @brief パーティクルシステムのメインモジュール
/// Unityの「Main Module」に相当
class MainModule : public ParticleModuleT<ParticleMainData> {
public:
    using SimulationSpace = ParticleSimulationSpace;
    using MainData = ParticleMainData;

    MainModule();
    ~MainModule() = default;

    /// @brief 最大パーティクル数のハード上限（バッファ容量）を設定
    /// @note 所有するパーティクルシステムが初期化時に設定する。
    ///       ImGuiのスピン上限と実効値のクランプに使う（0 = 上限なし）。
    void SetCapacityLimit(uint32_t limit) { capacityLimit_ = limit; }

    /// @brief 最大パーティクル数のハード上限を取得
    uint32_t GetCapacityLimit() const { return capacityLimit_; }

    /// @brief 放出元の周期の割合 cycleRatio（0〜1）での始めの値の範囲
    ParticleStartRange EvaluateStartRange(float cycleRatio) const;

    /// @brief 範囲と粒の乱数（particle.seed）から、粒の寿命・大きさ・回転・色を決める
    void ApplyStartValues(const ParticleStartRange& range, Particle& particle) const;

    /// @brief 範囲と粒の乱数から始めの速さを決める
    static float PickStartSpeed(const ParticleStartRange& range, uint32_t seed);

    /// @brief パーティクルの初期回転を生成（ランダム性を適用）
    /// @return 回転（ラジアン）
    Vector3 GenerateStartRotation() const;

#ifdef CORE_EDITOR
    /// @brief ImGuiデバッグ表示
    /// @return UIに変更があった場合true
    bool ShowImGui();
#endif

private:
    uint32_t capacityLimit_ = 0;  // maxParticlesのハード上限（0 = 未設定）

    /// @brief ランダム値を生成（-range ～ +range）
    /// @param base 基本値
    /// @param randomness ランダム性（0.0～1.0）
    /// @return ランダム値
    float ApplyRandomness(float base, float randomness) const;
};
}
