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
    /// @brief 骨で動くモデルの布（付いていく先を、骨で変形した頂点から取る）
    inline constexpr uint32_t kInstanceSkinned = 1u << 2;
    /// @brief 付いていく先から離れてよい距離に限りがある
    inline constexpr uint32_t kInstanceLimited = 1u << 3;
    /// @brief 休んでいた布を、付いていく先からのずれを保ったまま今の姿勢へ移す
    inline constexpr uint32_t kInstanceResume = 1u << 4;
    /// @brief ほかの布と自分の折り重なりから離れる
    inline constexpr uint32_t kInstanceSeparate = 1u << 5;

    /// @brief 動いていない頂点を書く（1 フレーム前の位置を今の位置と同じにする）
    inline constexpr uint32_t kPassStill = 1u << 0;
    /// @brief 骨で動くモデルの布（付いていく先か、頂点の骨だけの位置を、骨で変形した頂点から取る）
    inline constexpr uint32_t kPassSkinned = 1u << 1;
    /// @brief ほかの布のどちら側に居たかの記憶が無い（前のフレームで、布どうしを離していない）
    inline constexpr uint32_t kPassForgetSides = 1u << 2;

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
        float distanceRatio = 1.0f;        ///< 動ける距離（Instance::maxDistance に対する比。0〜1）
        uint32_t modelVertex = 0;          ///< 付いていく先を取るモデルの頂点（骨で動くモデル）
        uint32_t sheet = 0;                ///< 三角形でつながった、ひとつながりの布の番号
        float radius = 0.0f;               ///< ほかの布が触れる、粒子のまわりの円い面の半径 [m]
        uint32_t restNormal = 0;           ///< 最初の形の法線（モデルのローカル座標。八面体の写像を 16 ビットずつ詰めた値）
    };
    static constexpr Cb::Field kParticleFields[] = {
        CB_FIELD(Particle, restPosition), CB_FIELD(Particle, area), CB_FIELD(Particle, cloth),
        CB_FIELD(Particle, flags), CB_FIELD(Particle, triangleBegin), CB_FIELD(Particle, triangleCount),
        CB_FIELD(Particle, tetherAnchor), CB_FIELD(Particle, tetherLength), CB_FIELD(Particle, frameNeighbor),
        CB_FIELD(Particle, distanceRatio),
        CB_FIELD(Particle, modelVertex), CB_FIELD(Particle, sheet), CB_FIELD(Particle, radius),
        CB_FIELD(Particle, restNormal),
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

    /// @brief 粒子が付いていく先（骨か持ち主の動きだけで決まる位置。計算の座標）
    struct Target {
        Vector3 from{};   ///< フレームの始めの位置
        Vector3 to{};     ///< フレームの終わりの位置
        Vector3 normal{}; ///< 面の表の向き（骨で動くモデルだけ。ほかは 0）
    };
    static constexpr Cb::Field kTargetFields[] = {
        CB_FIELD(Target, from), CB_FIELD(Target, to), CB_FIELD(Target, normal),
    };
    CB_VERIFY_STRIDE(Target, kTargetFields);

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
        uint32_t particle = 0; ///< kNoParticle なら、元の頂点のまま動かない
        Vector3 normal{};  ///< 枠の (接線, 従法線, 法線) の成分
        Vector3 tangent{}; ///< 枠の (接線, 従法線, 法線) の成分
        uint32_t modelVertex = 0; ///< モデルの頂点の番号
    };
    static constexpr Cb::Field kVertexFields[] = {
        CB_FIELD(Vertex, particle), CB_FIELD(Vertex, normal), CB_FIELD(Vertex, tangent), CB_FIELD(Vertex, modelVertex),
    };
    CB_VERIFY_STRIDE(Vertex, kVertexFields);

    /// @brief 粒子の間にあって、3 つの粒子の面に付いて行く頂点（粗い布で計算する細かい服）
    struct Follower {
        uint32_t particles[3] = {};
        float follow = 1.0f;      ///< 布の動きに付いて行く割合（0 で、骨か持ち主の動きだけで決まる位置）
        float weightB = 0.0f;     ///< 2 つ目と 3 つ目の粒子の重み（1 つ目は残り）
        float weightC = 0.0f;
        uint32_t modelVertex = 0; ///< モデルの頂点の番号
        Vector3 offset{};         ///< 面の上の点からのずれ（面の枠の (接線, 従法線, 法線) の成分）[m]
        Vector3 normal{};         ///< 面の枠の成分
        Vector3 tangent{};        ///< 面の枠の成分
    };
    static constexpr Cb::Field kFollowerFields[] = {
        CB_FIELD(Follower, particles), CB_FIELD(Follower, follow), CB_FIELD(Follower, weightB),
        CB_FIELD(Follower, weightC), CB_FIELD(Follower, modelVertex), CB_FIELD(Follower, offset),
        CB_FIELD(Follower, normal), CB_FIELD(Follower, tangent),
    };
    CB_VERIFY_STRIDE(Follower, kFollowerFields);
    /// @brief 3 つの粒子の平らな面から、粒子の法線に沿って丸めた面へ寄せる割合
    inline constexpr float kFollowerCurve = 0.75f;

    /// @brief 布 1 枚ごとの、このフレームの値
    /// @details 計算の座標は、ワールドと同じ向きと大きさで、原点を持ち主の位置に置く
    struct Instance {
        Matrix4x4 world{};         ///< モデルのローカル → 計算の座標
        Matrix4x4 toLocal{};       ///< 計算の座標 → モデルのローカル
        Matrix4x4 previousToLocal{}; ///< 前に計算したときの計算の座標 → モデルのローカル
        Matrix4x4 carry{};         ///< 前に計算したときの計算の座標 → 今の計算の座標
        Vector3 gravity{};         ///< [m/s²]
        float damping = 0.0f;      ///< 速度の減る速さ [1/s]
        Vector3 wind{};            ///< 風の速さ [m/s]
        float inverseDensity = 0.0f; ///< 重さの逆数 [m²/kg]
        Vector3 compliance{};      ///< 制約の種類ごとの柔らかさ（0 で伸びない。曲がりは、制約の長さが 0.1m のときの値）
        float tetherScale = 1.0f;  ///< 固定粒子から離れてよい距離の倍率
        Vector3 origin{};          ///< 計算の座標の原点（ワールド）[m]
        float turbulenceTravel = 0.0f; ///< 風の乱れの模様が風下へ流れた距離 [m]
        uint32_t flags = 0;        ///< kInstance で始まる印の組み合わせ
        uint32_t colliderBegin = 0; ///< 当たる球・カプセル・箱の始まりと数
        uint32_t colliderCount = 0;
        uint32_t collisionTriangleBegin = 0; ///< 当たる三角形の始まりと数
        uint32_t collisionTriangleCount = 0;
        float thickness = 0.0f;    ///< 当たる物の表面から浮かせる距離 [m]
        float friction = 0.0f;
        float maxDistance = 0.0f;    ///< 付いていく先から離れてよい距離の上限 [m]
        float insideDistance = 0.0f; ///< 付いていく先の面より裏へ入ってよい距離 [m]
        float clothGap = 0.0f;       ///< ほかの布と、自分の折り重なりから離れる距離（2 枚の layerDepth を足して使う。0 で離れない）[m]
        float layerDepth = 0.0f;     ///< 厚みのある服の、粒子の面から裏の面までの深さ [m]
        uint32_t impulseBegin = 0;   ///< 吹き飛ばす力の始まりと数
        uint32_t impulseCount = 0;
        uint32_t padding[3] = {};
    };
    static constexpr Cb::Field kInstanceFields[] = {
        CB_FIELD(Instance, world), CB_FIELD(Instance, toLocal), CB_FIELD(Instance, previousToLocal),
        CB_FIELD(Instance, carry), CB_FIELD(Instance, gravity), CB_FIELD(Instance, damping),
        CB_FIELD(Instance, wind), CB_FIELD(Instance, inverseDensity), CB_FIELD(Instance, compliance),
        CB_FIELD(Instance, tetherScale), CB_FIELD(Instance, origin), CB_FIELD(Instance, turbulenceTravel),
        CB_FIELD(Instance, flags), CB_FIELD(Instance, colliderBegin), CB_FIELD(Instance, colliderCount),
        CB_FIELD(Instance, collisionTriangleBegin), CB_FIELD(Instance, collisionTriangleCount),
        CB_FIELD(Instance, thickness), CB_FIELD(Instance, friction), CB_FIELD(Instance, maxDistance),
        CB_FIELD(Instance, insideDistance), CB_FIELD(Instance, clothGap), CB_FIELD(Instance, layerDepth),
        CB_FIELD(Instance, impulseBegin), CB_FIELD(Instance, impulseCount), CB_FIELD(Instance, padding),
    };
    CB_VERIFY_STRIDE(Instance, kInstanceFields);

    /// @brief 1 点から外へ布を吹き飛ばす力（受けたフレームに 1 度だけ、速度を足す）
    struct Impulse {
        Vector3 center{};     ///< 中心（計算の座標）
        float radius = 0.0f;  ///< 届く距離 [m]
        float speed = 0.0f;   ///< 中心で足す速さ [m/s]（届く距離の端で 0 になる。負なら吸い寄せる）
        float padding[3] = {};
    };
    static constexpr Cb::Field kImpulseFields[] = {
        CB_FIELD(Impulse, center), CB_FIELD(Impulse, radius), CB_FIELD(Impulse, speed), CB_FIELD(Impulse, padding),
    };
    CB_VERIFY_STRIDE(Impulse, kImpulseFields);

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
    /// @brief 粒子 1 個がフレームの中で離れる、ほかの粒子の面の数
    inline constexpr uint32_t kNearParticles = 12;
    /// @brief 近くの面を探す範囲に、動く分として付ける余りの上限 [m]
    inline constexpr float kNearClothMargin = 0.05f;

    /// @brief 近くの布を探す格子に入れた粒子
    struct GridNode {
        Vector3 position{};          ///< ワールドの位置
        uint32_t next = kNoParticle; ///< 同じマスの次の粒子
        Vector3 velocity{};          ///< 速度 [m/s]
        float radius = 0.0f;         ///< 粒子のまわりの円い面の半径 [m]
    };
    static constexpr Cb::Field kGridNodeFields[] = {
        CB_FIELD(GridNode, position), CB_FIELD(GridNode, next), CB_FIELD(GridNode, velocity),
        CB_FIELD(GridNode, radius),
    };
    CB_VERIFY_STRIDE(GridNode, kGridNodeFields);

    /// @brief 粒子が、近くの布の面から離れる動き
    struct Separation {
        Vector3 offset{};   ///< 動かす量 [m]（離れなくてよければ 0）
        float padding0 = 0.0f;
        Vector3 velocity{}; ///< 触れている所の、2 枚の布の平均の速さ [m/s]
        float padding1 = 0.0f;
    };
    static constexpr Cb::Field kSeparationFields[] = {
        CB_FIELD(Separation, offset), CB_FIELD(Separation, padding0), CB_FIELD(Separation, velocity),
        CB_FIELD(Separation, padding1),
    };
    CB_VERIFY_STRIDE(Separation, kSeparationFields);

    /// @brief 布 1 枚の粒子を囲む箱と、いちばん速い粒子の速さ（1m あたり kBoundsScale の整数。計算の座標で表す）
    struct Bounds {
        int32_t low[3] = { INT32_MAX, INT32_MAX, INT32_MAX };
        int32_t speed = 0;
        int32_t high[3] = { INT32_MIN, INT32_MIN, INT32_MIN };
        int32_t padding = 0;
    };
    static_assert(sizeof(Bounds) == 32, "ClothBounds.CS.hlsl の kClothBoundsStride と合わせること");
    inline constexpr float kBoundsScale = 1024.0f;

    /// Block::count に付ける印：半分の回数で進める布
    inline constexpr uint32_t kBlockHalfRate = 1u << 31;

    /// @brief スレッドグループ 1 つが処理する、連続した粒子か制約
    struct Block {
        uint32_t begin = 0;
        uint32_t count = 0; ///< 数（半分の回数で進める布は、kBlockHalfRate を足す）
    };
    static constexpr Cb::Field kBlockFields[] = {
        CB_FIELD(Block, begin), CB_FIELD(Block, count),
    };
    CB_VERIFY_STRIDE(Block, kBlockFields);

    /// @brief ディスパッチごとのルート定数
    struct PassConstants {
        uint32_t begin = 0;       ///< 処理するブロックの始まり（頂点を書く段では、頂点の始まり）
        uint32_t count = 0;       ///< 処理するブロックの数（頂点を書く段では、頂点の数）
        float stepSeconds = 0.0f; ///< 細かく分けた 1 回の時間 [s]
        float stepEnd = 1.0f;     ///< この回の終わりの、フレームの中での位置（0〜1）
        uint32_t cloth = 0;       ///< 頂点を書く布の番号
        uint32_t flags = 0;       ///< kPassStill / kPassSkinned / kPassForgetSides
        float frameSeconds = 0.0f; ///< フレームで進める時間の合計 [s]
        float halfRateScale = 1.0f; ///< 半分の回数で進める布の、1 回の時間の倍率
        float gridCell = 1.0f;     ///< 近くの布を探す格子の、マスの 1 辺 [m]
        uint32_t gridMask = 0;     ///< 格子の表の大きさ - 1（表の大きさは 2 の累乗）
        float nearGap = 0.0f;      ///< 布どうしを離す距離の、いちばん大きい値 [m]
        uint32_t padding = 0;
    };
    static constexpr Cb::Field kPassConstantsFields[] = {
        CB_FIELD(PassConstants, begin), CB_FIELD(PassConstants, count), CB_FIELD(PassConstants, stepSeconds),
        CB_FIELD(PassConstants, stepEnd), CB_FIELD(PassConstants, cloth), CB_FIELD(PassConstants, flags),
        CB_FIELD(PassConstants, frameSeconds), CB_FIELD(PassConstants, halfRateScale),
        CB_FIELD(PassConstants, gridCell), CB_FIELD(PassConstants, gridMask), CB_FIELD(PassConstants, nearGap),
        CB_FIELD(PassConstants, padding),
    };
    CB_VERIFY_LAYOUT(PassConstants, kPassConstantsFields);
}
