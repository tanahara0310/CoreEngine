using namespace CoreEngine;

// ライトの試験：縦の軸のまわりに首を振る
[DisplayName("試験：首を振る")]
class SwingProbe : ScriptComponent
{
    [Tooltip("首を振る速さ [rad/s]（0 で止める）")]
    float speed = 0.8f;

    [Tooltip("首を振る角度（片側）[rad]")]
    float range = 0.6f;

    private float baseYaw_ = 0.0f;
    private float phase_ = 0.0f;

    void Start()
    {
        baseYaw_ = owner.transform.rotation.y;
    }

    void Update()
    {
        phase_ += speed * Time::DeltaTime();
        Turn(sin(phase_) * range);
    }

    // 首を止めて、向きを決める
    void SetAngle(float yaw)
    {
        speed = 0.0f;
        range = 0.0f;
        baseYaw_ += yaw;
        Turn(0.0f);
        Log("SwingProbe: 向き " + formatFloat(baseYaw_, "", 0, 2));
    }

    private void Turn(float yaw)
    {
        Vector3 rotation = owner.transform.rotation;
        rotation.y = baseYaw_ + yaw;
        owner.transform.rotation = rotation;
    }
}
