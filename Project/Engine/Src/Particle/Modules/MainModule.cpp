#include "pch.h"
#include "MainModule.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "Math/MathCore.h"
#include "Particle/Core/Particle.h"

#ifdef CORE_EDITOR
#include "Editor/ImGui/ImguiManager.h"
#include "Editor/Inspector/InspectorLayout.h"
#include "Editor/ImGui/Widgets/ParticleValueFields.h"
#endif


namespace CoreEngine
{
MainModule::MainModule() {
    // デフォルト値を設定
    data_.duration = 5.0f;
    data_.looping = true;
    data_.playOnAwake = true;
    data_.maxParticles = 1000;
    data_.simulationSpace = SimulationSpace::World;

    data_.startRotation = { 0.0f, 0.0f, 0.0f };
    data_.startRotationRandomness = 0.0f;

    data_.gravityModifier = 0.0f;
}

ParticleStartRange MainModule::EvaluateStartRange(float cycleRatio) const {
    ParticleStartRange range;
    range.lifetimeMin = data_.startLifetime.EvaluateMin(cycleRatio);
    range.lifetimeMax = data_.startLifetime.EvaluateMax(cycleRatio);
    range.speedMin = data_.startSpeed.EvaluateMin(cycleRatio);
    range.speedMax = data_.startSpeed.EvaluateMax(cycleRatio);
    const float sizeMin = data_.startSize.EvaluateMin(cycleRatio);
    const float sizeMax = data_.startSize.EvaluateMax(cycleRatio);
    range.size3D = data_.startSize3D;
    if (data_.startSize3D) {
        range.sizeMin = { sizeMin, data_.startSizeY.EvaluateMin(cycleRatio), data_.startSizeZ.EvaluateMin(cycleRatio) };
        range.sizeMax = { sizeMax, data_.startSizeY.EvaluateMax(cycleRatio), data_.startSizeZ.EvaluateMax(cycleRatio) };
    } else {
        range.sizeMin = { sizeMin, sizeMin, sizeMin };
        range.sizeMax = { sizeMax, sizeMax, sizeMax };
    }
    range.colorMin = data_.startColor.EvaluateMin(cycleRatio);
    range.colorMax = data_.startColor.EvaluateMax(cycleRatio);
    range.colorJitter = data_.startColorRandomness;
    return range;
}

void MainModule::ApplyStartValues(const ParticleStartRange& range, Particle& particle) const {
    using namespace ParticleRandomChannel;
    const uint32_t seed = particle.seed;
    const auto pick = [seed](float a, float b, uint32_t channel) {
        return a + (b - a) * ParticleRandom01(seed, channel);
    };

    const float sizeX = pick(range.sizeMin.x, range.sizeMax.x, kStartSizeX);
    const float sizeY = pick(range.sizeMin.y, range.sizeMax.y, range.size3D ? kStartSizeY : kStartSizeX);
    const float sizeZ = pick(range.sizeMin.z, range.sizeMax.z, range.size3D ? kStartSizeZ : kStartSizeX);
    particle.transform.scale = { (std::max)(sizeX, 0.0f), (std::max)(sizeY, 0.0f), (std::max)(sizeZ, 0.0f) };
    particle.initialScale = particle.transform.scale;

    particle.transform.rotate = GenerateStartRotation();

    const float colorRandom = ParticleRandom01(seed, kStartColor);
    Vector4 color = {
        range.colorMin.x + (range.colorMax.x - range.colorMin.x) * colorRandom,
        range.colorMin.y + (range.colorMax.y - range.colorMin.y) * colorRandom,
        range.colorMin.z + (range.colorMax.z - range.colorMin.z) * colorRandom,
        range.colorMin.w + (range.colorMax.w - range.colorMin.w) * colorRandom,
    };
    if (range.colorJitter > 0.0f) {
        const auto jitter = [&](uint32_t channel) {
            return (std::max)(1.0f + range.colorJitter * (2.0f * ParticleRandom01(seed, kColorJitter + channel) - 1.0f), 0.0f);
        };
        color.x *= jitter(0);
        color.y *= jitter(1);
        color.z *= jitter(2);
        color.w *= jitter(3);
    }
    particle.color = color;
    particle.initialColor = color;

    particle.lifeTime = (std::max)(pick(range.lifetimeMin, range.lifetimeMax, kStartLifetime), kMinParticleLifetime);
    particle.currentTime = 0.0f;
}

float MainModule::PickStartSpeed(const ParticleStartRange& range, uint32_t seed) {
    return range.speedMin + (range.speedMax - range.speedMin) * ParticleRandom01(seed, ParticleRandomChannel::kStartSpeed);
}

Vector3 MainModule::GenerateStartRotation() const {
    float randomness = data_.startRotationRandomness;
    // 度からラジアンに変換
    constexpr float kDegToRad = MathCore::Constants::kDegToRad;
    return {
 ApplyRandomness(data_.startRotation.x, randomness) * kDegToRad,
        ApplyRandomness(data_.startRotation.y, randomness) * kDegToRad,
        ApplyRandomness(data_.startRotation.z, randomness) * kDegToRad
    };
}

float MainModule::ApplyRandomness(float base, float randomness) const {
    if (randomness <= 0.0f) {
        return base;
    }

    // -randomness ～ +randomness の範囲でランダム値を生成
    float range = base * randomness;
    float randomValue = random_.GetFloat(-range, range);
    float result = base + randomValue;
    return (result < 0.0f) ? 0.0f : result;  // 負の値を防ぐ
}

#ifdef CORE_EDITOR
bool MainModule::ShowImGui() {
    bool changed = false;

    // ===== システム =====
    UI::SectionHeader("システム");

    changed |= UI::DragFloat("継続時間（秒）", data_.duration, 0.1f, 0.1f, 60.0f, "%.1f");
    UI::SameLine();
    UI::HelpMarker(
        "エミッターが1サイクル動作する時間。\n"
        "ループONの場合はこの時間ごとに繰り返します。\n"
        "個々の粒の寿命は下の「寿命」で設定します。\n"
        "注意: バースト時刻がこの時間を超えていると、継続時間の終了時に強制発火します。");

    changed |= UI::Widgets::ToggleSwitch("ループ", &data_.looping);
    UI::Tooltip("継続時間の終了後、自動的に最初から繰り返します");

    changed |= UI::Widgets::ToggleSwitch("起動時に再生", &data_.playOnAwake);
    UI::Tooltip("シーン開始時に自動的に再生を始めます");

    {
        int maxParticles = static_cast<int>(data_.maxParticles);
        const int hardLimit = (capacityLimit_ > 0) ? static_cast<int>(capacityLimit_) : 100000;
        if (ImGui::DragInt("最大パーティクル数", &maxParticles, 10, 1, hardLimit)) {
            data_.maxParticles = static_cast<uint32_t>(std::clamp(maxParticles, 1, hardLimit));
            changed = true;
        }
        if (capacityLimit_ > 0) {
            UI::SameLine();
            char help[128];
            std::snprintf(help, sizeof(help),
                "同時に存在できる粒子数の上限。\nこのシステムのバッファ容量は %u です（それ以上は設定しても反映されません）。",
                capacityLimit_);
            UI::HelpMarker(help);
        }
    }

    {
        const char* spaceNames[] = { "ローカル（エミッターに追従）", "ワールド（放出後は独立）" };
        changed |= InspectorLayout::EnumCombo("シミュレーション空間", data_.simulationSpace, spaceNames);
    }

    // ===== パーティクル初期値（Unityの Start～ に相当） =====
    UI::SectionHeader("パーティクル初期値");

    UI::HintF("曲線の形では、横は放出元の周期（左 = 周期の始め、右 = 終わり）");
    {
        UI::Widgets::ParticleValueFieldSpec spec;
        spec.lifetimeAxis = false;
        spec.minValue = 0.0f;
        spec.dragSpeed = 0.05f;
        spec.help = "粒1つが生成されてから消えるまでの時間（秒）。\n上の「継続時間」（エミッター全体の動作時間）とは別の設定です。";
        changed |= UI::Widgets::ParticleValueField("寿命（秒）", data_.startLifetime, spec);

        spec.minValue = -100.0f;
        spec.dragSpeed = 0.1f;
        spec.help = "放出時の速さ。飛ぶ方向は「初速方向」モジュールで設定します。";
        changed |= UI::Widgets::ParticleValueField("速さ", data_.startSpeed, spec);

        changed |= UI::Widgets::ToggleSwitch("大きさを軸ごとに決める", &data_.startSize3D);
        spec.minValue = 0.0f;
        spec.dragSpeed = 0.01f;
        spec.help = "粒の始めの大きさ。寿命で変える倍率は「サイズ」モジュールで設定します。";
        if (data_.startSize3D) {
            changed |= UI::Widgets::ParticleValueField("大きさ X", data_.startSize, spec);
            spec.help = nullptr;
            changed |= UI::Widgets::ParticleValueField("大きさ Y", data_.startSizeY, spec);
            changed |= UI::Widgets::ParticleValueField("大きさ Z", data_.startSizeZ, spec);
        } else {
            changed |= UI::Widgets::ParticleValueField("大きさ", data_.startSize, spec);
        }
    }

    changed |= UI::DragVec3("回転（度）", data_.startRotation, 1.0f, -180.0f, 180.0f);
    changed |= UI::SliderFloat("回転ランダム幅", data_.startRotationRandomness, 0.0f, 1.0f, "%.2f");

    {
        UI::Widgets::ParticleColorFieldSpec spec;
        spec.lifetimeAxis = false;
        spec.help = "粒の始めの色。寿命で変える色は「カラー」モジュールで設定します。";
        changed |= UI::Widgets::ParticleColorField("色", data_.startColor, spec);
    }
    changed |= UI::SliderFloat("色のばらつき（チャンネルごと）", data_.startColorRandomness, 0.0f, 1.0f, "%.2f");
    UI::Tooltip("赤・緑・青・アルファを、それぞれ別の乱数で ± この割合だけずらします");

    // ===== 物理 =====
    UI::SectionHeader("物理");
    changed |= UI::DragFloat("重力係数", data_.gravityModifier, 0.1f, -2.0f, 2.0f, "%.1f");
    UI::SameLine();
    UI::HelpMarker("「外力」モジュールの重力に掛かる係数。\n0.0 = 重力なし / 1.0 = 通常 / 負の値 = 逆方向（上昇）");

    return changed;
}
#endif
}
