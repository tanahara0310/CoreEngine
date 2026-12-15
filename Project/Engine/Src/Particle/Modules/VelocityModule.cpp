#include "pch.h"
#include "VelocityModule.h"
#include "Particle/Core/Particle.h"

#ifdef CORE_EDITOR
#include "Editor/ImGui/Widgets/ParticleValueFields.h"
#endif

namespace CoreEngine
{

using namespace CoreEngine::MathCore;

VelocityModule::VelocityModule() {
    data_.startSpeed = { 0.0f, 1.0f, 0.0f };
    data_.randomSpeedRange = { 1.0f, 1.0f, 1.0f };
    data_.useRandomDirection = true;
}

void VelocityModule::ApplyInitialVelocity(Particle& particle) {
    if (!enabled_) {
        particle.velocity = { 0.0f, 1.0f, 0.0f };  // デフォルトは上向き
        return;
    }

    // 注意: 速度の"大きさ"はMainModuleのstartSpeedで設定されます
    // このモジュールは速度の"方向"のみを決定します

    Vector3 direction = data_.startSpeed;

    if (data_.useRandomDirection) {
        direction = GenerateRandomDirection();
        
        // ランダム方向の場合のみ、ランダム範囲を方向に適用（方向の揺らぎ）
        if (data_.randomSpeedRange.x > 0.0f || 
            data_.randomSpeedRange.y > 0.0f || 
            data_.randomSpeedRange.z > 0.0f) {
            
            Vector3 randomOffset = {
                random_.GetFloat(-data_.randomSpeedRange.x, data_.randomSpeedRange.x),
                random_.GetFloat(-data_.randomSpeedRange.y, data_.randomSpeedRange.y),
                random_.GetFloat(-data_.randomSpeedRange.z, data_.randomSpeedRange.z)
            };

            direction.x += randomOffset.x;
            direction.y += randomOffset.y;
            direction.z += randomOffset.z;
        }
    }

    // 方向ベクトルを正規化（MathCore関数を使用）
    direction = CoreEngine::Normalize(direction);
    if (!data_.useRandomDirection && data_.spreadAngle > 0.0f) {
        direction = SpreadDirection(direction);
    }

    // 方向ベクトルを設定（大きさは1.0に正規化済み）
    // MainModuleのstartSpeedが後で掛けられるので、ここでは方向のみを設定
    particle.velocity = direction;
}

Vector3 ParticleOrbitMotion::Apply(const Vector3& position, float deltaTime) const {
    Vector3 offset = position - center;

    const float angularSpeed = Length(angularVelocity);
    const float angle = angularSpeed * deltaTime;
    if (angle > 1.0e-7f) {
        const Vector3 axis = angularVelocity * (1.0f / angularSpeed);
        const float c = std::cos(angle);
        const float s = std::sin(angle);
        offset = offset * c + Cross(axis, offset) * s + axis * (Dot(axis, offset) * (1.0f - c));
    }

    if (radial != 0.0f) {
        const float distance = Length(offset);
        if (distance > 1.0e-5f) {
            const float next = (std::max)(distance + radial * deltaTime, 0.0f);
            offset = offset * (next / distance);
        }
    }
    return center + offset;
}

ParticleOrbitMotion VelocityModule::MakeOrbitMotion(const Matrix4x4& emitterWorld) const {
    ParticleOrbitMotion motion;
    const bool hasOrbital = data_.orbital.x != 0.0f || data_.orbital.y != 0.0f || data_.orbital.z != 0.0f;
    if (!enabled_ || (!hasOrbital && data_.radial == 0.0f)) {
        return motion;
    }

    const Vector3 axisX = Normalize(Vector3{ emitterWorld.m[0][0], emitterWorld.m[0][1], emitterWorld.m[0][2] });
    const Vector3 axisY = Normalize(Vector3{ emitterWorld.m[1][0], emitterWorld.m[1][1], emitterWorld.m[1][2] });
    const Vector3 axisZ = Normalize(Vector3{ emitterWorld.m[2][0], emitterWorld.m[2][1], emitterWorld.m[2][2] });
    motion.center = MathCore::CoordinateTransform::TransformCoord(data_.orbitalOffset, emitterWorld);
    motion.angularVelocity = axisX * data_.orbital.x + axisY * data_.orbital.y + axisZ * data_.orbital.z;
    motion.radial = data_.radial;
    motion.enabled = true;
    return motion;
}

#ifdef CORE_EDITOR
bool VelocityModule::ShowImGui() {
    bool changed = false;

    UI::Hint("パーティクルが飛んでいく「方向」を決めます（速さはメインの「速度」で設定）");

    // 方向モード選択
    if (ImGui::RadioButton("ランダム方向", data_.useRandomDirection)) {
        if (!data_.useRandomDirection) {
            data_.useRandomDirection = true;
            changed = true;
        }
    }
    UI::SameLine();
    if (ImGui::RadioButton("指定方向", !data_.useRandomDirection)) {
        if (data_.useRandomDirection) {
            data_.useRandomDirection = false;
            changed = true;
        }
    }

    if (data_.useRandomDirection) {
        // ランダムモード: 軸ごとの広がりのみ意味を持つ
        changed |= UI::DragVec3("軸ごとの広がり", data_.randomSpeedRange, 0.1f, 0.0f, 5.0f);
        UI::SameLine();
        UI::HelpMarker("ランダム方向に各軸±この値の偏りを加えます。\n例: Yだけ大きくすると上下方向へ飛びやすくなります。\n(0,0,0) で全方向に均等。");
    } else {
        // 指定方向モード
        if (UI::DragVec3("方向", data_.startSpeed, 0.01f, -1.0f, 1.0f)) {
            changed = true;
        }
        UI::SameLine();
        UI::HelpMarker("全パーティクルがこの方向へ飛びます。\n長さは自動的に1に正規化されるため、比率だけが意味を持ちます。");

        Vector3 normalized = CoreEngine::Normalize(data_.startSpeed);
        UI::HintF("正規化後: (%.2f, %.2f, %.2f)", normalized.x, normalized.y, normalized.z);

        changed |= UI::SliderFloat("広がり", data_.spreadAngle, 0.0f, 180.0f, "%.0f°");
        UI::SameLine();
        UI::HelpMarker("方向のまわりへ散らす円すいの半分の角。\n0 で全部まっすぐ、30 で扇のように、90 で半球、180 で全方向へ飛びます。");
    }

    {
        UI::Widgets::ParticleValueFieldSpec spec;
        spec.dragSpeed = 0.01f;
        spec.help = "動く速さに掛ける倍率（向きは変えない）。\n曲線の横は寿命（左 = 生まれた時、右 = 消える時）。\n1 から 0 へ下げると、飛び出してから止まる動きになります。";
        changed |= UI::Widgets::ParticleValueField("寿命の速さの倍率", data_.speedOverLifetime, spec);
    }

    UI::SectionHeader("軌道と放射");
    changed |= UI::DragVec3("軌道", data_.orbital, 0.05f);
    UI::SameLine();
    UI::HelpMarker("粒を中心のまわりで回す速さ（放出元の X・Y・Z 軸ごと・ラジアン/秒）。\nY だけにすると床と平行に回ります。\n寿命の速さの倍率も掛かります。");
    changed |= UI::DragVec3("中心のずらし", data_.orbitalOffset, 0.05f);
    UI::SameLine();
    UI::HelpMarker("回る中心を放出元からずらす量（放出元の向きで m）。\n放出元を中心から離して置き、ずらしで中心へ戻すと、\nリボンが中心のまわりにらせんを描きます。");
    changed |= UI::DragFloat("放射", data_.radial, 0.05f);
    UI::SameLine();
    UI::HelpMarker("中心から離れる速さ（m/秒）。\n負にすると中心へ寄り、中心で止まります。");

    return changed;
}
#endif

Vector3 VelocityModule::GenerateRandomDirection() {
    Vector3 direction = {
        random_.GetFloatSigned(),
        random_.GetFloatSigned(),
        random_.GetFloatSigned()
    };

    // 正規化（MathCore関数を使用）
    return CoreEngine::Normalize(direction);
}

Vector3 VelocityModule::SpreadDirection(const Vector3& direction) {
    // 球の面積が高さに比例するので、軸からの角は余弦を均等に選ぶ
    const float cosLimit = std::cos(data_.spreadAngle * Constants::kDegToRad);
    const float cosAngle = 1.0f - random_.GetFloat() * (1.0f - cosLimit);
    const float sinAngle = std::sqrt((std::max)(0.0f, 1.0f - cosAngle * cosAngle));
    const float turn = random_.GetFloat() * 2.0f * Constants::kPi;

    const Vector3 helper = std::abs(direction.y) < 0.99f ? Vector3{ 0.0f, 1.0f, 0.0f } : Vector3{ 1.0f, 0.0f, 0.0f };
    const Vector3 side = CoreEngine::Normalize(Cross(helper, direction));
    const Vector3 up = Cross(direction, side);
    return direction * cosAngle + (side * std::cos(turn) + up * std::sin(turn)) * sinAngle;
}
}
