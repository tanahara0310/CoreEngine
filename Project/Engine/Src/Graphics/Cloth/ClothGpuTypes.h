#pragma once

#include "Graphics/Shader/CBufferLayout.h"
#include "Math/Matrix/Matrix4x4.h"
#include "Math/Vector/Vector3.h"

#include <cstdint>

/// @file
/// @brief 布の計算のシェーダと共有する型
/// @warning Shaders/Include/Cloth/ClothSimulation.hlsli の同じ名前の構造体と一致させること

namespace CoreEngine::ClothGpu
{
    /// @brief 粒子が無いことを表す番号
    inline constexpr uint32_t kNoParticle = 0xffffffffu;

    /// @brief 固定した粒子（持ち主と一緒に動く）
    inline constexpr uint32_t kParticlePinned = 1u << 0;

    /// @brief 最初の形から始める
    inline constexpr uint32_t kInstanceReset = 1u << 0;
    /// @brief 速度を 0 にする
    inline constexpr uint32_t kInstanceClearVelocity = 1u << 1;

    /// @brief 頂点を初めて書く（1 フレーム前の位置を今の位置と同じにする）
    inline constexpr uint32_t kPassFirstWrite = 1u << 0;

    /// @brief 制約の種類
    enum class ConstraintKind : uint32_t {
        Stretch = 0, ///< 縦横の伸び
        Shear = 1,   ///< 四角形の対角線（ひし形へのつぶれ）
        Bend = 2,    ///< 1 つ飛びの粒子（曲がり）
    };
    /// @brief Constraint::clothAndKind の下位で種類に使うビット数
    inline constexpr uint32_t kConstraintKindBits = 2;

    /// @brief 粒子 1 つ分の変わらない値
    struct Particle {
        Vector3 restPosition{};            ///< 最初の形の位置（モデルのローカル座標）
        float area = 0.0f;                 ///< 受け持つ面積 [m²]
        uint32_t cloth = 0;                ///< 布の番号
        uint32_t flags = 0;                ///< kParticlePinned
        uint32_t triangleBegin = 0;        ///< まわりの三角形の一覧の始まり
        uint32_t triangleCount = 0;        ///< まわりの三角形の数
        uint32_t tetherAnchor = kNoParticle; ///< 離れてよい距離を測る相手の固定粒子
        float tetherLength = 0.0f;         ///< 相手までの布の上の距離 [m]
        uint32_t frameNeighbor = 0;        ///< 接線の向きを決めるとなりの粒子
        uint32_t padding = 0;
    };
    static constexpr Cb::Field kParticleFields[] = {
        CB_FIELD(Particle, restPosition), CB_FIELD(Particle, area), CB_FIELD(Particle, cloth),
        CB_FIELD(Particle, flags), CB_FIELD(Particle, triangleBegin), CB_FIELD(Particle, triangleCount),
        CB_FIELD(Particle, tetherAnchor), CB_FIELD(Particle, tetherLength), CB_FIELD(Particle, frameNeighbor),
        CB_FIELD(Particle, padding),
    };
    CB_VERIFY_STRIDE(Particle, kParticleFields);

    /// @brief 粒子のまわりの三角形 1 枚の、残り 2 つの粒子（巻き順のまま）
    struct ParticleTriangle {
        uint32_t next = 0;
        uint32_t previous = 0;
    };
    static constexpr Cb::Field kParticleTriangleFields[] = {
        CB_FIELD(ParticleTriangle, next), CB_FIELD(ParticleTriangle, previous),
    };
    CB_VERIFY_STRIDE(ParticleTriangle, kParticleTriangleFields);

    /// @brief 2 つの粒子の距離の制約
    struct Constraint {
        uint32_t a = 0;
        uint32_t b = 0;
        float restLength = 0.0f;   ///< 保つ距離 [m]
        uint32_t clothAndKind = 0; ///< 布の番号 << kConstraintKindBits | ConstraintKind
    };
    static constexpr Cb::Field kConstraintFields[] = {
        CB_FIELD(Constraint, a), CB_FIELD(Constraint, b), CB_FIELD(Constraint, restLength),
        CB_FIELD(Constraint, clothAndKind),
    };
    CB_VERIFY_STRIDE(Constraint, kConstraintFields);

    /// @brief 描く頂点が乗る粒子と、その粒子の枠で見た法線・接線
    struct Vertex {
        uint32_t particle = 0;
        Vector3 normal{};  ///< 枠の (接線, 従法線, 法線) の成分
        Vector3 tangent{}; ///< 枠の (接線, 従法線, 法線) の成分
        float padding = 0.0f;
    };
    static constexpr Cb::Field kVertexFields[] = {
        CB_FIELD(Vertex, particle), CB_FIELD(Vertex, normal), CB_FIELD(Vertex, tangent), CB_FIELD(Vertex, padding),
    };
    CB_VERIFY_STRIDE(Vertex, kVertexFields);

    /// @brief 布 1 枚ごとの、このフレームの値
    /// @details 計算の座標は、ワールドと同じ向きと大きさで、原点を持ち主の位置に置く
    struct Instance {
        Matrix4x4 world{};         ///< モデルのローカル → 計算の座標
        Matrix4x4 previousWorld{}; ///< 前に計算したときの world（今の計算の座標で表す）
        Matrix4x4 toLocal{};       ///< 計算の座標 → モデルのローカル
        Matrix4x4 carry{};         ///< 前に計算したときの計算の座標 → 今の計算の座標
        Vector3 gravity{};         ///< [m/s²]
        float damping = 0.0f;      ///< 速度の減る速さ [1/s]
        Vector3 wind{};            ///< 風の速さ [m/s]
        float inverseDensity = 0.0f; ///< 重さの逆数 [m²/kg]
        Vector3 compliance{};      ///< 制約の種類ごとの柔らかさ（0 で伸びない。曲がりは、制約の長さが 0.1m のときの値）
        float tetherScale = 1.0f;  ///< 固定粒子から離れてよい距離の倍率
        Vector3 origin{};          ///< 計算の座標の原点（ワールド）[m]
        float turbulenceTravel = 0.0f; ///< 風の乱れの模様が風下へ流れた距離 [m]
        uint32_t flags = 0;        ///< kInstanceReset / kInstanceClearVelocity
        uint32_t padding[3] = { 0, 0, 0 };
    };
    static constexpr Cb::Field kInstanceFields[] = {
        CB_FIELD(Instance, world), CB_FIELD(Instance, previousWorld), CB_FIELD(Instance, toLocal),
        CB_FIELD(Instance, carry), CB_FIELD(Instance, gravity), CB_FIELD(Instance, damping),
        CB_FIELD(Instance, wind), CB_FIELD(Instance, inverseDensity), CB_FIELD(Instance, compliance),
        CB_FIELD(Instance, tetherScale), CB_FIELD(Instance, origin), CB_FIELD(Instance, turbulenceTravel),
        CB_FIELD(Instance, flags), CB_FIELD_AS(Instance, padding, Cb::Uint3),
    };
    CB_VERIFY_STRIDE(Instance, kInstanceFields);

    /// @brief ディスパッチごとのルート定数
    struct PassConstants {
        uint32_t begin = 0;       ///< 処理する要素の始まり
        uint32_t count = 0;       ///< 処理する要素の数
        float stepSeconds = 0.0f; ///< 細かく分けた 1 回の時間 [s]
        float stepEnd = 1.0f;     ///< この回の終わりの、フレームの中での位置（0〜1）
        uint32_t cloth = 0;       ///< 頂点を書く布の番号
        uint32_t flags = 0;       ///< kPassFirstWrite
        uint32_t padding[2] = { 0, 0 };
    };
    static constexpr Cb::Field kPassConstantsFields[] = {
        CB_FIELD(PassConstants, begin), CB_FIELD(PassConstants, count), CB_FIELD(PassConstants, stepSeconds),
        CB_FIELD(PassConstants, stepEnd), CB_FIELD(PassConstants, cloth), CB_FIELD(PassConstants, flags),
        CB_FIELD_AS(PassConstants, padding, Cb::Uint2),
    };
    CB_VERIFY_LAYOUT(PassConstants, kPassConstantsFields);
}
