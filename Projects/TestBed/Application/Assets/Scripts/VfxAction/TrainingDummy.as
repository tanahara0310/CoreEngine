using namespace CoreEngine;

// 叩かれると傾いて、ばねで起き上がる訓練用の人形。火の攻撃を受けるとしばらく燃える
[DisplayName("剣と魔法：訓練用の人形")]
class TrainingDummy : ScriptComponent
{
    [Range(10.0f, 400.0f)] [Tooltip("起き上がるばねの強さ")]
    float stiffness = 110.0f;

    [Range(0.5f, 20.0f)] [Tooltip("揺れの収まる速さ")]
    float damping = 5.0f;

    [Range(0.1f, 1.4f)] [Tooltip("傾ける最大の角度 rad")]
    float maxTilt = 0.75f;

    [Range(0.0f, 10.0f)] [Tooltip("燃え続ける時間 s")]
    float burnSeconds = 3.0f;

    private Vector3 baseRotation_;
    private Vector2 tilt_;
    private Vector2 speed_;
    private float burnTime_ = 0.0f;
    private GameObject@ fire_;
    private GameObject@ pivot_;
    private GameObject@ body_;
    private GameObject@ camera_;
    private GameObject@ player_;
    private float opacity_ = 1.0f;

    void Start()
    {
        array<GameObject@>@ children = owner.GetChildren();
        if (children.length() > 0) {
            @pivot_ = children[0];
            array<GameObject@>@ parts = pivot_.GetChildren();
            if (parts.length() > 0) {
                @body_ = parts[0];
            }
        } else {
            Warn("TrainingDummy: 傾ける子がありません");
        }
        VisualEffects::Prewarm("Application/Assets/Effects/Action/Burning.vfx", 3);
        @camera_ = owner.FindObject("MainCamera");
        array<GameObject@>@ players = owner.FindObjectsWithTag("Player");
        if (players.length() > 0) {
            @player_ = players[0];
        }
    }

    // direction の向きへ power の強さで押す
    void Hit(const Vector3&in direction, float power, bool fire)
    {
        const Vector3 push = Normalize(Vector3(direction.x, 0.0f, direction.z));
        speed_ = speed_ + Vector2(push.x, push.z) * (power * 5.0f);
        if (fire) {
            burnTime_ = burnSeconds;
            if (fire_ is null) {
                @fire_ = VisualEffects::PlayAttached("Application/Assets/Effects/Action/Burning.vfx", pivot_);
            }
        }
    }

    void Update()
    {
        const float dt = Min(Time::DeltaTime(), 0.033f);
        speed_ = speed_ - (tilt_ * stiffness + speed_ * damping) * dt;
        tilt_ = tilt_ + speed_ * dt;
        const float amount = Length(tilt_);
        if (amount > maxTilt) {
            tilt_ = tilt_ * (maxTilt / amount);
        }
        if (pivot_ !is null) {
            pivot_.transform.rotation = Vector3(tilt_.y, 0.0f, -tilt_.x);
        }

        UpdateOpacity();

        if (fire_ is null) {
            return;
        }
        burnTime_ -= Time::DeltaTime();
        if (burnTime_ <= 0.0f) {
            fire_.visualEffect.Stop();
            @fire_ = null;
        }
    }

    // カメラと主人公の間に立っているあいだは、網目で透かす
    private void UpdateOpacity()
    {
        if (body_ is null || camera_ is null || player_ is null) {
            return;
        }
        const Vector3 eye = camera_.transform.position;
        const Vector3 at = owner.transform.position;
        const Vector3 goal = player_.transform.position;
        const Vector2 along = Vector2(goal.x - eye.x, goal.z - eye.z);
        const Vector2 to = Vector2(at.x - eye.x, at.z - eye.z);
        const float t = Clamp(Dot(to, along) / Max(LengthSquared(along), 1.0e-4f), 0.0f, 1.0f);
        const float side = Length(to - along * t);
        const float wanted = t < 0.8f && side < 0.75f ? 0.22f : 1.0f;

        const float next = Lerp(opacity_, wanted, 1.0f - exp(-12.0f * Time::UnscaledDeltaTime()));
        if (abs(next - opacity_) > 1.0e-4f) {
            opacity_ = abs(next - wanted) < 0.01f ? wanted : next;
            body_.material.color = Vector4(1.0f, 1.0f, 1.0f, opacity_);
        }
    }
}
