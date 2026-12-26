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
        uint32_t colliderBegin = 0; ///< 当たる球・カプセル・箱の始まりと数
        uint32_t colliderCount = 0;
        uint32_t collisionTriangleBegin = 0; ///< 当たる三角形の始まりと数
        uint32_t collisionTriangleCount = 0;
        float thickness = 0.0f;    ///< 当たる物の表面から浮かせる距離 [m]
        float friction = 0.0f;
        uint32_t padding = 0;
    };
    static constexpr Cb::Field kInstanceFields[] = {
        CB_FIELD(Instance, world), CB_FIELD(Instance, previousWorld), CB_FIELD(Instance, toLocal),
        CB_FIELD(Instance, carry), CB_FIELD(Instance, gravity), CB_FIELD(Instance, damping),
        CB_FIELD(Instance, wind), CB_FIELD(Instance, inverseDensity), CB_FIELD(Instance, compliance),
        CB_FIELD(Instance, tetherScale), CB_FIELD(Instance, origin), CB_FIELD(Instance, turbulenceTravel),
        CB_FIELD(Instance, flags), CB_FIELD(Instance, colliderBegin), CB_FIELD(Instance, colliderCount),
        CB_FIELD(Instance, collisionTriangleBegin), CB_FIELD(Instance, collisionTriangleCount),
        CB_FIELD(Instance, thickness), CB_FIELD(Instance, friction), CB_FIELD(Instance, padding),
    };
    CB_VERIFY_STRIDE(Instance, kInstanceFields);

    /// @brief 布が当たる球・カプセル・箱
    /// @details どれも、箱のまわりに半径を付けた形として持つ（球は大きさ 0 の箱、カプセルは Y だけ大きさのある箱）。位置はワールド。
    struct Collider {
        Vector3 fromCenter{};  ///< フレームの始めの中心
        float radius = 0.0f;
        Vector3 toCenter{};    ///< フレームの終わりの中心
        Vector3 fromAxisX{};
        Vector3 fromAxisY{};
        Vector3 toAxisX{};
        Vector3 toAxisY{};
        Vector3 halfExtents{};
    };
    static constexpr Cb::Field kColliderFields[] = {
        CB_FIELD(Collider, fromCenter), CB_FIELD(Collider, radius), CB_FIELD(Collider, toCenter),
        CB_FIELD(Collider, fromAxisX), CB_FIELD(Collider, fromAxisY), CB_FIELD(Collider, toAxisX),
        CB_FIELD(Collider, toAxisY), CB_FIELD(Collider, halfExtents),
    };
    CB_VERIFY_STRIDE(Collider, kColliderFields);

    /// @brief 表からだけ当たる三角形
    inline constexpr uint32_t kTriangleOneSided = 1u << 0;
    /// @brief 内と外のはっきりした形の三角形（中へ入った粒子も、外へ戻す）
    inline constexpr uint32_t kTriangleClosed = 1u << 1;

    /// @brief 布が当たる三角形（位置はワールド）
    struct CollisionTriangle {
        Vector3 a{};
        uint32_t flags = 0; ///< kTriangleOneSided / kTriangleClosed
        Vector3 b{};
        Vector3 c{};
        Vector3 normal{};   ///< 表の向き（長さ 1）
    };
    static constexpr Cb::Field kCollisionTriangleFields[] = {
        CB_FIELD(CollisionTriangle, a), CB_FIELD(CollisionTriangle, flags), CB_FIELD(CollisionTriangle, b),
        CB_FIELD(CollisionTriangle, c), CB_FIELD(CollisionTriangle, normal),
    };
    CB_VERIFY_STRIDE(CollisionTriangle, kCollisionTriangleFields);

    /// @brief 粒子 1 個がフレームの中で調べる三角形の数
    inline constexpr uint32_t kNearTriangles = 8;

    /// @brief 布 1 枚の粒子を囲む箱と、いちばん速い粒子の速さ（1m あたり kBoundsScale の整数。計算の座標で表す）
    struct Bounds {
        int32_t low[3] = { INT32_MAX, INT32_MAX, INT32_MAX };
        int32_t speed = 0;
        int32_t high[3] = { INT32_MIN, INT32_MIN, INT32_MIN };
        int32_t padding = 0;
    };
    static_assert(sizeof(Bounds) == 32, "ClothBounds.CS.hlsl の kClothBoundsStride と合わせること");
    inline constexpr float kBoundsScale = 1024.0f;

    /// @brief ディスパッチごとのルート定数
    struct PassConstants {
        uint32_t begin = 0;       ///< 処理する要素の始まり
        uint32_t count = 0;       ///< 処理する要素の数
        float stepSeconds = 0.0f; ///< 細かく分けた 1 回の時間 [s]
        float stepEnd = 1.0f;     ///< この回の終わりの、フレームの中での位置（0〜1）
        uint32_t cloth = 0;       ///< 頂点を書く布の番号
        uint32_t flags = 0;       ///< kPassFirstWrite
        float frameSeconds = 0.0f; ///< フレームで進める時間の合計 [s]
        uint32_t padding = 0;
    };
    static constexpr Cb::Field kPassConstantsFields[] = {
        CB_FIELD(PassConstants, begin), CB_FIELD(PassConstants, count), CB_FIELD(PassConstants, stepSeconds),
        CB_FIELD(PassConstants, stepEnd), CB_FIELD(PassConstants, cloth), CB_FIELD(PassConstants, flags),
        CB_FIELD(PassConstants, frameSeconds), CB_FIELD(PassConstants, padding),
    };
    CB_VERIFY_LAYOUT(PassConstants, kPassConstantsFields);
}
