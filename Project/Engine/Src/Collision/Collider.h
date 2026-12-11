#pragma once

#include "CollisionInfo.h"
#include "CollisionLayer.h"
#include "CollisionShape.h"
#include "Collision/Mesh/CollisionMeshLibrary.h"
#include "Math/Geometry/Intersect.h"
#include "Math/Geometry/MeshView.h"
#include "Math/Matrix/Matrix4x4.h"
#include "Physics/PhysicsKey.h"

#include <cstdint>
#include <memory>

namespace CoreEngine
{
class GameObject;

/// @brief 衝突判定の 1 単位（仮想関数を持たないデータクラス）
/// @details 形状は CollisionShape のタグで持ち、判定は VisitWorldShape で取り出したワールド形状を Math/Geometry へ渡して行う。
/// @note 所有権は GameObject（ColliderComponent）側。CollisionWorld は借用するだけ。
class Collider {
public:
    Collider();
    Collider(GameObject* owner, const CollisionShape& shape, CollisionLayer layer);

    /// @brief このコライダーの一意 ID
    /// @details 生成順に振られ再利用されない。衝突履歴のキーに使っても ABA 問題が起きない。
    uint64_t GetId() const { return id_; }

    // ===== 判定 =====

    /// @brief 他のコライダーと交差しているか
    /// @param other 相手
    /// @param outContact 省略可。接触情報（法線は this から other へ向かう）
    bool Intersects(const Collider& other, Geometry::Contact* outContact = nullptr) const;

    // ===== ワールド空間の形状 =====

    /// @brief ワールド空間の中心座標（オフセットとスケール適用後）
    Vector3 GetWorldCenter() const;

    /// @brief ワールド空間の球（type != Sphere でも外接球として使える）
    Geometry::Sphere GetWorldSphere() const;

    /// @brief ワールド空間の AABB（type != Box でも外接 AABB として使える）
    /// @note ボックスが回転している場合は、回転後の箱に外接する AABB を返す。
    ///       持ち主の行列と形と三角形が前と同じなら、前に出した箱を返す。
    Geometry::AABB GetWorldAABB() const;

    /// @brief ワールド空間の向き付きボックス（type != Box でも外接ボックスとして使える）
    Geometry::OBB GetWorldOBB() const;

    /// @brief ワールド空間のカプセル（type != Capsule でも外接カプセルとして使える）
    /// @note 軸はオーナーの上方向。半径は最大スケール、全高は上方向のスケールが乗る。
    Geometry::Capsule GetWorldCapsule() const;

    /// @brief ワールドに置いたメッシュの形（type != Mesh や三角形がまだ無いときは何とも当たらない見え方）
    Geometry::MeshView GetWorldMeshView() const;

    /// @brief オーナーのワールドスケール（未設定なら等倍）
    Vector3 GetWorldScale() const;

    // ===== メッシュの形 =====

    /// @brief メッシュの形の三角形を取り直す（出どころと LOD の段が変わっていなければ何もしない）
    /// @note 当たりを調べる前に毎フレーム呼ぶ。type != Mesh なら持っている三角形を捨てる。
    void RefreshMesh();

    /// @brief メッシュの形の状態
    CollisionMeshStatus GetMeshStatus() const { return meshStatus_; }

    /// @brief メッシュの形の三角形（まだ無ければ nullptr）
    const Geometry::TriangleMesh* GetMesh() const { return mesh_.get(); }

    /// @brief メッシュの形の三角形を直接持たせる（モデルから取らず、RefreshMesh でも取り直さない）
    /// @note 形の種類を Mesh にする。nullptr を渡すと、モデルから取る形に戻す
    void SetProvidedMesh(std::shared_ptr<const Geometry::TriangleMesh> mesh);

    /// @brief 箱として見たときのローカルの大きさ（箱はその大きさ・メッシュは三角形を包む箱の大きさ）
    Vector3 GetLocalBoxSize() const;

    // ===== 形状 =====

    const CollisionShape& GetShape() const { return shape_; }
    void SetShape(const CollisionShape& shape) { shape_ = shape; boundsValid_ = false; }
    ColliderShapeType GetShapeType() const { return shape_.type; }

    /// @brief 球とカプセルの半径を変更する（Box 形状には無効）
    void SetRadius(float radius);
    /// @brief ボックスのサイズを変更する（Sphere / Capsule 形状には無効）
    void SetSize(const Vector3& size);
    /// @brief カプセルの全高を変更する（他の形状には無効）
    void SetHeight(float height);
    /// @brief ローカルオフセットを変更する
    void SetOffset(const Vector3& offset) { shape_.offset = offset; boundsValid_ = false; }

    // ===== プロパティ =====

    void SetLayer(CollisionLayer layer) { layer_ = layer; }
    CollisionLayer GetLayer() const { return layer_; }

    void SetOwner(GameObject* owner) { owner_ = owner; frameCached_ = false; boundsValid_ = false; }
    GameObject* GetOwner() const { return owner_; }

    void SetEnabled(bool enabled) { isEnabled_ = enabled; }
    bool IsEnabled() const { return isEnabled_; }

    /// @brief 通知専用か（true = めり込みを解消しない）
    /// @note 現状 3D 側に押し出しは無いので常にトリガー相当。Phase 4 で使う。
    void SetTrigger(bool isTrigger) { isTrigger_ = isTrigger; }
    bool IsTrigger() const { return isTrigger_; }

    /// @brief 動かないコライダーか
    /// @note Phase 5 のブロードフェーズが再挿入を省略するために使う。
    void SetStatic(bool isStatic) { isStatic_ = isStatic; }
    bool IsStatic() const { return isStatic_; }

    /// @brief このフレームでぶつかった強さ（N・s）
    /// @note 物理が毎フレーム書き込む。衝突の通知へそのまま渡す。
    float GetLastImpulse() const { return lastImpulse_; }

    /// @brief ぶつかった強さを記録する（大きい方を残す）
    void AccumulateImpulse(PhysicsKey, float impulse)
    {
        if (impulse > lastImpulse_) { lastImpulse_ = impulse; }
    }

    /// @brief 記録した強さを消す
    void ClearImpulse(PhysicsKey) { lastImpulse_ = 0.0f; }

    /// @brief 物理が扱うコライダーか
    /// @note 物理側が毎フレーム立てる。立っているものが絡む接触は、めり込みの解消を物理へ任せる。
    void SetSimulated(PhysicsKey, bool isSimulated) { isSimulated_ = isSimulated; }
    bool IsSimulated() const { return isSimulated_; }

    // ===== 衝突イベント（オーナーへ転送） =====

    /// @param contact 接触情報。normal は this から other へ向かう向き。
    void OnCollisionEnter(Collider* other, const Geometry::Contact& contact);
    /// @brief 接触が続いている間、毎フレーム呼ばれる
    void OnCollisionStay(Collider* other, const Geometry::Contact& contact);

    /// @note Exit は接触が切れた後なので接触情報を持たない
    void OnCollisionExit(Collider* other);

private:
    /// @brief 持ち主のワールドの位置・向き・拡大縮小
    struct WorldFrame {
        Vector3 position{ 0.0f, 0.0f, 0.0f };
        Vector3 axes[3] = { { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } };  ///< 正規化した向き
        Vector3 scale{ 1.0f, 1.0f, 1.0f };
    };

    /// @brief 持ち主の位置・向き・拡大縮小を取る
    /// @note 持ち主のワールド行列が前に取ったときと同じなら、前に出した値を返す。
    ///       行列が変わったときは外接の箱の控えも捨てる。持ち主が無ければ原点・ワールド軸・等倍。
    const WorldFrame& GetWorldFrame() const;

    /// @brief オフセットを持ち主の向きと拡大縮小で置いた、ワールドの中心
    Vector3 WorldCenterIn(const WorldFrame& frame) const;

    uint64_t       id_ = 0;
    CollisionShape shape_{};
    GameObject*    owner_ = nullptr;
    CollisionLayer layer_ = CollisionLayer::Default;
    bool           isEnabled_ = true;
    bool           isTrigger_ = true;
    bool           isStatic_ = false;
    bool           isSimulated_ = false;
    float          lastImpulse_ = 0.0f;

    std::shared_ptr<const Geometry::TriangleMesh> mesh_;
    const void*         meshKey_ = nullptr;   ///< 三角形を取ったときの出どころ
    int                 meshLod_ = -1;        ///< 三角形を取ったときの LOD の段
    CollisionMeshStatus meshStatus_ = CollisionMeshStatus::None;
    bool                meshProvided_ = false; ///< 三角形を SetProvidedMesh で直接持っているか

    mutable WorldFrame     frame_;                 ///< GetWorldFrame が出した値
    mutable Matrix4x4      frameMatrix_{};         ///< frame_ を出したときの持ち主の行列
    mutable bool           frameCached_ = false;   ///< frame_ が持ち主の行列から出したものか
    mutable Geometry::AABB bounds_;                ///< GetWorldAABB が出した箱
    mutable bool           boundsValid_ = false;   ///< bounds_ を使えるか
};

/// @brief スケールの 3 軸の大きさのうち最大のもの（球の半径に掛ける倍率）
float MaxAbsScale(const Vector3& scale);

/// @brief カプセルのワールドの半径（半径に横 2 軸のスケールの大きさのうち大きい方を掛ける）
float WorldCapsuleRadius(const CollisionShape& shape, const Vector3& scale);

/// @brief コライダーの形の種類に合うワールド空間の形状を取り出して f に渡す
/// @details 球は Geometry::Sphere、カプセルは Geometry::Capsule、メッシュは Geometry::MeshView、
///          箱は Geometry::OBB を渡し、f の戻り値を返す。
template <typename Func>
decltype(auto) VisitWorldShape(const Collider& collider, Func&& f)
{
    static_assert(static_cast<int>(ColliderShapeType::Count) == 4,
        "ColliderShapeType を足したら VisitWorldShape に case を足す");

    switch (collider.GetShapeType()) {
    case ColliderShapeType::Sphere:
        return f(collider.GetWorldSphere());
    case ColliderShapeType::Capsule:
        return f(collider.GetWorldCapsule());
    case ColliderShapeType::Mesh:
        return f(collider.GetWorldMeshView());
    case ColliderShapeType::Box:
    default:
        return f(collider.GetWorldOBB());
    }
}
}
