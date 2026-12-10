using namespace CoreEngine;

// 草の試験：カメラを左右へゆっくり振る（葉が溶けない・残像を引かないかを見る）
[DisplayName("試験：草を見るカメラの首振り")]
class GrassCameraProbe : ScriptComponent
{
    [Tooltip("首を振る速さ [rad/s]（0 で止める）")]
    float turnSpeed = 0.0f;

    [Tooltip("振る幅（片側）[rad]")]
    float turnRange = 0.6f;

    private float baseYaw_ = 0.0f;
    private float phase_ = 0.0f;

    void Start()
    {
        baseYaw_ = owner.transform.rotation.y;
    }

    void Update()
    {
        if (turnSpeed <= 0.0f || turnRange <= 0.0f) {
            return;
        }
        phase_ += turnSpeed / turnRange * Time::DeltaTime();
        Vector3 rotation = owner.transform.rotation;
        rotation.y = baseYaw_ + sin(phase_) * turnRange;
        owner.transform.rotation = rotation;
    }

    void SetTurnSpeed(float speed)
    {
        turnSpeed = speed;
        Log("GrassCameraProbe: 首を振る速さ " + formatFloat(speed, "", 0, 2));
    }
}
