using namespace CoreEngine;

// 置いたエフェクトを決まった間隔で頭から流し直す（swing なら流すたびに Z 軸で振る）
[DisplayName("見本：エフェクトを繰り返す")]
class VfxSampleReplay : ScriptComponent
{
    [Tooltip("流し直す間隔 [s]")]
    float interval = 3.0f;

    [Tooltip("流すたびに Z 軸で振る（剣の軌跡）")]
    bool swing = false;

    [Tooltip("振り始めの角度 [度]")]
    float swingFrom = 150.0f;

    [Tooltip("振り終わりの角度 [度]")]
    float swingTo = 10.0f;

    [Tooltip("振る時間 [s]")]
    float swingTime = 0.3f;

    private float timer_ = 0.0f;
    private Vector3 baseRotation_;

    void Start()
    {
        baseRotation_ = owner.transform.rotation;
        Replay();
    }

    void Replay()
    {
        timer_ = 0.0f;
        if (swing) {
            Turn(swingFrom);
        }
        VisualEffect@ effect = owner.visualEffect;
        if (effect !is null) {
            effect.Restart();
        }
    }

    void Turn(float degrees)
    {
        owner.transform.rotation = Vector3(baseRotation_.x, baseRotation_.y, degrees * 3.14159265f / 180.0f);
    }

    void Update()
    {
        timer_ += Time::DeltaTime();
        if (swing && swingTime > 0.0f) {
            float t = Clamp(timer_ / swingTime, 0.0f, 1.0f);
            t = t * t * (3.0f - 2.0f * t);
            Turn(Lerp(swingFrom, swingTo, t));
        }
        if (interval > 0.0f && timer_ >= interval) {
            Replay();
        }
    }
}
