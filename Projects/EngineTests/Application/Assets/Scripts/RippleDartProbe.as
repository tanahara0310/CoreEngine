using namespace CoreEngine;

// 波紋の試験：決めた範囲の中で、乱数で選んだ点へ次々と向きを変えて走る。ときどき急に止まる。
// 速さは点ごとに選び直し、加速の上限まで一気に向きと速さを変える。種が同じなら毎回同じ道筋になる
[DisplayName("試験：不規則に走る")]
class RippleDartProbe : ScriptComponent
{
    [Tooltip("走る範囲の真ん中の X [m]")]
    float centerX = 0.0f;

    [Tooltip("走る範囲の真ん中の Z [m]")]
    float centerZ = 2.0f;

    [Tooltip("走る範囲の X の半分の幅 [m]")]
    float halfWidth = 4.5f;

    [Tooltip("走る範囲の Z の半分の幅 [m]")]
    float halfDepth = 2.5f;

    [Tooltip("1 区間で選ぶ速さの下限 [m/s]")]
    float minSpeed = 3.0f;

    [Tooltip("1 区間で選ぶ速さの上限 [m/s]")]
    float maxSpeed = 9.0f;

    [Tooltip("1 秒あたりに変えられる速度の大きさの上限 [m/s]")]
    float acceleration = 40.0f;

    [Tooltip("点に着いたときに止まる割合（0〜1）")]
    float stopChance = 0.25f;

    [Tooltip("乱数の種")]
    int seed = 7;

    private RandomStream@ random_;
    private Vector3 position_;
    private Vector3 velocity_;
    private Vector3 target_;
    private float legSpeed_ = 0.0f;
    private float stopSeconds_ = 0.0f;

    void Start()
    {
        @random_ = RandomStream(uint(seed));
        position_ = Vector3(centerX, owner.transform.position.y, centerZ);
        velocity_ = Vector3(0.0f, 0.0f, 0.0f);
        owner.transform.position = position_;
        PickTarget();
    }

    void Update()
    {
        const float dt = Time::DeltaTime();
        if (dt <= 0.0f || random_ is null) {
            return;
        }

        Vector3 desired(0.0f, 0.0f, 0.0f);
        if (stopSeconds_ > 0.0f) {
            stopSeconds_ -= dt;
        } else {
            const float dx = target_.x - position_.x;
            const float dz = target_.z - position_.z;
            const float distance = sqrt(dx * dx + dz * dz);
            if (distance < 0.4f) {
                if (random_.Uniform(0.0f, 1.0f) < stopChance) {
                    stopSeconds_ = random_.Uniform(0.3f, 1.2f);
                }
                PickTarget();
            } else {
                desired = Vector3(dx / distance * legSpeed_, 0.0f, dz / distance * legSpeed_);
            }
        }

        // 加速の上限まで、今の速度を目標の速度へ寄せる
        float changeX = desired.x - velocity_.x;
        float changeZ = desired.z - velocity_.z;
        const float change = sqrt(changeX * changeX + changeZ * changeZ);
        const float limit = acceleration * dt;
        if (change > limit) {
            changeX *= limit / change;
            changeZ *= limit / change;
        }
        velocity_.x += changeX;
        velocity_.z += changeZ;

        position_.x = Clamp(position_.x + velocity_.x * dt, centerX - halfWidth - 1.0f, centerX + halfWidth + 1.0f);
        position_.z = Clamp(position_.z + velocity_.z * dt, centerZ - halfDepth - 1.0f, centerZ + halfDepth + 1.0f);
        owner.transform.position = position_;

        const float speed = sqrt(velocity_.x * velocity_.x + velocity_.z * velocity_.z);
        if (speed > 0.5f) {
            Vector3 rotation = owner.transform.rotation;
            rotation.y = atan2(velocity_.x, velocity_.z);
            owner.transform.rotation = rotation;
        }
    }

    // 今の位置から 2.5m 以上離れた点を範囲の中から選び、その区間の速さを決める
    private void PickTarget()
    {
        for (int i = 0; i < 16; ++i) {
            target_ = Vector3(
                centerX + random_.Uniform(-halfWidth, halfWidth), position_.y,
                centerZ + random_.Uniform(-halfDepth, halfDepth));
            const float dx = target_.x - position_.x;
            const float dz = target_.z - position_.z;
            if (dx * dx + dz * dz >= 2.5f * 2.5f) {
                break;
            }
        }
        legSpeed_ = random_.Uniform(minSpeed, maxSpeed);
    }
}
