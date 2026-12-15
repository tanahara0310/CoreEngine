#pragma once

#include "ParticleModule.h"
#include "Math/MathCore.h"
#include "Particle/Core/ParticleCurve.h"

struct Particle;

namespace CoreEngine
{
/// @brief 初速の設定（方向とランダム範囲。VelocityModule）
struct ParticleVelocityData {
    // 速度の方向（自動的に正規化されます）
    Vector3 startSpeed = { 0.0f, 1.0f, 0.0f };

    // 方向のランダム範囲（正規化後に適用）
    Vector3 randomSpeedRange = { 1.0f, 1.0f, 1.0f };

    // 完全ランダム方向を使用するか
    bool useRandomDirection = true;

    // 指定した方向のまわりへ散らす円すいの半分の角（度。0 で全部まっすぐ・180 で全方向）
    float spreadAngle = 0.0f;

    // 速さに掛ける倍率（時間 = 寿命の割合）
    ParticleValue speedOverLifetime = ParticleValue::MakeConstant(1.0f);

    Vector3 orbital = { 0.0f, 0.0f, 0.0f };       ///< 中心のまわりを回る速さ（放出元の X・Y・Z 軸ごと・ラジアン/秒）
    Vector3 orbitalOffset = { 0.0f, 0.0f, 0.0f }; ///< 回る中心を放出元からずらす量（放出元の向きで m）
    float radial = 0.0f;                          ///< 中心から離れる速さ（m/秒・負なら中心へ寄る）
};

/// @brief 粒を中心のまわりで回し、中心から離す動き（ワールドの値）
struct ParticleOrbitMotion {
    Vector3 center = { 0.0f, 0.0f, 0.0f };          ///< 回る中心
    Vector3 angularVelocity = { 0.0f, 0.0f, 0.0f }; ///< 回る速さ（向きが軸・長さがラジアン/秒）
    float radial = 0.0f;                            ///< 中心から離れる速さ（m/秒）
    bool enabled = false;

    /// @brief 位置を中心のまわりで回し、中心から離す（中心へ寄るときは中心で止める）
    /// @param position 今の位置
    /// @param deltaTime 進める時間（寿命の速さの倍率を掛けた秒）
    Vector3 Apply(const Vector3& position, float deltaTime) const;
};

/// @brief パーティクルの速度モジュール
/// 注意: 初期速度の大きさはMainModuleで設定します
/// このモジュールは速度の方向のみを決定します
class VelocityModule : public ParticleModuleT<ParticleVelocityData> {
public:
    using VelocityData = ParticleVelocityData;

    VelocityModule();
    ~VelocityModule() = default;

    /// @brief パーティクルに初期速度を適用
    /// @param particle 対象のパーティクル
    void ApplyInitialVelocity(Particle& particle);

    /// @brief 放出元の行列から、軌道と放射の動きをワールドの値で作る（モジュールが無効か値が 0 なら enabled が false）
    ParticleOrbitMotion MakeOrbitMotion(const Matrix4x4& emitterWorld) const;

#ifdef CORE_EDITOR
    /// @brief ImGuiデバッグ表示
    /// @return UIに変更があった場合true
    bool ShowImGui();
#endif

private:
    /// @brief ランダムな方向ベクトルを生成
    /// @return ランダムな方向ベクトル
    Vector3 GenerateRandomDirection();

    /// @brief direction のまわりの円すい（半分の角 spreadAngle）の中から、向きを均等に選ぶ
    /// @param direction 円すいの軸（長さ 1）
    Vector3 SpreadDirection(const Vector3& direction);
};
}
