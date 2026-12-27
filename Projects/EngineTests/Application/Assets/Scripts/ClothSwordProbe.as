using namespace CoreEngine;

// 布を斜めに突き抜ける棒の後ろから、布を押して払う。速すぎてコライダーでは当たらない剣の代わり
[DisplayName("試験：棒で布を払う")]
class ClothSwordProbe : ScriptComponent
{
    [ObjectRef] [Tooltip("払う布")]
    GameObject@ target;

    [Tooltip("左右へ振る幅の半分 [m]")]
    float halfWidth = 1.1f;

    [Tooltip("布の手前と奥へ出る幅 [m]")]
    float depth = 0.35f;

    [Tooltip("1 往復の時間 [s]")]
    float period = 3.0f;

    [Tooltip("布へ伝える速さの割合")]
    float share = 0.3f;

    private Vector3 start_;
    private Vector3 previous_;
    private float time_ = 0.0f;

    void Start()
    {
        start_ = owner.transform.position;
        previous_ = start_;
    }

    void Update()
    {
        const float dt = Time::DeltaTime();
        if (dt <= 0.0f || target is null) {
            return;
        }
        time_ += dt;
        // 端で止まり、真ん中を一気に通り抜ける
        const float wave = sin(time_ * 6.2831853f / period);
        const float side = Clamp(wave * 6.0f, -1.0f, 1.0f);
        const Vector3 position = start_ + Vector3(side * halfWidth, 0.0f, side * depth);
        owner.transform.position = position;

        // 棒の通り過ぎた後ろから、進む向きへ押す
        const Vector3 movement = position - previous_;
        const float speed = Length(movement) / dt;
        if (speed > 1.0f) {
            const Vector3 behind = position - Normalize(movement) * 0.1f;
            target.cloth.AddImpulse(behind, 0.4f, speed * share);
        }
        previous_ = position;
    }
}
