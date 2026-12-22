using namespace CoreEngine;

// 映り込みの試験：カメラを左右へ往復させる・外から位置と向きを決める（動かしたときに像が尾を引かないかを見る）
[DisplayName("試験：左右へ動くカメラ")]
class SlideCameraProbe : ScriptComponent
{
    [Tooltip("左右へ動く速さ [m/s]（0 で止める）")]
    float slideSpeed = 0.0f;

    [Tooltip("左右へ動く幅（片側）[m]")]
    float slideRange = 1.5f;

    private Vector3 basePosition_;
    private float baseYaw_ = 0.0f;
    private float phase_ = 0.0f;

    void Start()
    {
        basePosition_ = owner.transform.position;
        baseYaw_ = owner.transform.rotation.y;
    }

    void Update()
    {
        if (slideSpeed <= 0.0f || slideRange <= 0.0f) {
            return;
        }
        phase_ += slideSpeed / slideRange * Time::DeltaTime();
        const float offset = sin(phase_) * slideRange;
        Vector3 position = basePosition_;
        position.x += cos(baseYaw_) * offset;
        position.z -= sin(baseYaw_) * offset;
        owner.transform.position = position;
    }

    void SetSlide(float speed, float range)
    {
        slideSpeed = speed;
        slideRange = range;
        Log("SlideCameraProbe: 左右へ動く速さ " + formatFloat(speed, "", 0, 2) + "・幅 " + formatFloat(range, "", 0, 2) + "m");
    }

    void SetPose(float x, float z, float height, float pitch, float yaw)
    {
        basePosition_ = Vector3(x, height, z);
        baseYaw_ = yaw;
        phase_ = 0.0f;
        owner.transform.position = basePosition_;
        owner.transform.rotation = Vector3(pitch, yaw, 0.0f);
    }
}
