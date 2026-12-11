using namespace CoreEngine;

// 草の試験：カメラを左右へゆっくり振る・地面に沿って前後へ動かす・外から位置と向きを決める（葉が溶けない・残像を引かない・段の切り替えで葉が入れ替わらないかを見る）
[DisplayName("試験：草を見るカメラ（首振り・前後）")]
class GrassCameraProbe : ScriptComponent
{
    [Tooltip("首を振る速さ [rad/s]（0 で止める）")]
    float turnSpeed = 0.0f;

    [Tooltip("振る幅（片側）[rad]")]
    float turnRange = 0.6f;

    [Tooltip("前後へ動く速さ [m/s]（0 で止める）")]
    float moveSpeed = 0.0f;

    [Tooltip("前後へ動く幅（片側）[m]")]
    float moveRange = 30.0f;

    [Tooltip("地面の高さに沿わせる（目の高さは下の値）")]
    bool followGround = false;

    [Tooltip("地面からの目の高さ [m]")]
    float eyeHeight = 1.7f;

    private float baseYaw_ = 0.0f;
    private float phase_ = 0.0f;
    private Vector3 basePosition_;
    private float movePhase_ = 0.0f;
    private Terrain@ terrain_;

    void Start()
    {
        baseYaw_ = owner.transform.rotation.y;
        basePosition_ = owner.transform.position;
        GameObject@ ground = owner.FindObject("Terrain");
        if (ground !is null) {
            @terrain_ = ground.terrain;
        }
        if (followGround && terrain_ !is null && terrain_.exists) {
            basePosition_.y = terrain_.GetHeight(basePosition_.x, basePosition_.z) + eyeHeight;
            owner.transform.position = basePosition_;
        }
    }

    void Update()
    {
        if (turnSpeed > 0.0f && turnRange > 0.0f) {
            phase_ += turnSpeed / turnRange * Time::DeltaTime();
            Vector3 rotation = owner.transform.rotation;
            rotation.y = baseYaw_ + sin(phase_) * turnRange;
            owner.transform.rotation = rotation;
        }
        if (moveSpeed > 0.0f && moveRange > 0.0f) {
            movePhase_ += moveSpeed / moveRange * Time::DeltaTime();
            const float offset = sin(movePhase_) * moveRange;
            Vector3 position = basePosition_;
            position.x += sin(baseYaw_) * offset;
            position.z += cos(baseYaw_) * offset;
            if (followGround && terrain_ !is null && terrain_.exists) {
                position.y = terrain_.GetHeight(position.x, position.z) + eyeHeight;
            }
            owner.transform.position = position;
        }
    }

    void SetTurnSpeed(float speed)
    {
        turnSpeed = speed;
        Log("GrassCameraProbe: 首を振る速さ " + formatFloat(speed, "", 0, 2));
    }

    void SetMoveSpeed(float speed)
    {
        moveSpeed = speed;
        Log("GrassCameraProbe: 前後へ動く速さ " + formatFloat(speed, "", 0, 2));
    }

    void SetPose(float x, float z, float height, float pitch, float yaw)
    {
        Vector3 position = Vector3(x, height, z);
        if (terrain_ !is null && terrain_.exists) {
            position.y += terrain_.GetHeight(x, z);
        }
        owner.transform.position = position;
        owner.transform.rotation = Vector3(pitch, yaw, 0.0f);
        basePosition_ = position;
        baseYaw_ = yaw;
        phase_ = 0.0f;
        movePhase_ = 0.0f;
        Log("GrassCameraProbe: 位置 " + formatFloat(x, "", 0, 2) + ", " + formatFloat(z, "", 0, 2)
            + "・地面から " + formatFloat(height, "", 0, 2) + "m");
    }
}
