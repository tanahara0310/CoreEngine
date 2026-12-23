using namespace CoreEngine;

// 映り込みの試験：置いた位置で縦の軸のまわりに回る
[DisplayName("試験：その場で回る")]
class SpinProbe : ScriptComponent
{
    [Tooltip("回る速さ [rad/s]（0 で止める）")]
    float speed = 0.0f;

    void Update()
    {
        Vector3 rotation = owner.transform.rotation;
        rotation.y += speed * Time::DeltaTime();
        owner.transform.rotation = rotation;
    }

    void SetSpeed(float value)
    {
        speed = value;
        Log("SpinProbe: 回る速さ " + formatFloat(value, "", 0, 2));
    }
}
