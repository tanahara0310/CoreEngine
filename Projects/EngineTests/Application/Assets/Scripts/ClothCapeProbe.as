using namespace CoreEngine;

// 円の上を、歩く・走る・ダッシュ・止まる・斬るの順に動き続ける
[DisplayName("試験：マントを着けて動く")]
class ClothCapeProbe : ScriptComponent
{
    [ObjectRef] [Tooltip("見た目の人型（アニメーター付きの子）")]
    GameObject@ model;

    [Range(0.5f, 10.0f)] [Tooltip("回る円の半径 [m]")]
    float radius = 1.9f;

    [Tooltip("決まった順に動きを変える（外すと Hold で決めた動きを続ける）")]
    bool cycle = true;

    private CharacterController@ controller_;
    private Vector3 center_;
    private string clip_;
    private float time_ = 0.0f;
    private float speed_ = 0.0f;
    private string held_ = "Idle";

    // 1 周ぶんの時間割り（始める時刻 [s] の順）
    private array<float> starts_ = { 0.0f, 3.0f, 6.0f, 6.45f, 8.0f, 8.6f, 9.2f, 10.2f };
    private array<string> clips_ = { "Walk", "Run", "Dash", "Idle", "Slash1", "Slash2", "Slash3", "Idle" };
    private float length_ = 12.0f;

    void Start()
    {
        @controller_ = owner.characterController;
        center_ = owner.transform.position - Vector3(0.0f, 0.0f, radius);
    }

    // 決まった動きを続ける（試験から呼ぶ）
    void Hold(const string&in clip)
    {
        cycle = false;
        held_ = clip;
    }

    // ほかの場所へ移す（試験から呼ぶ）
    void Warp(float x, float z)
    {
        const Vector3 to = Vector3(x, owner.transform.position.y, z);
        center_ = center_ + (to - owner.transform.position);
        owner.transform.position = to;
    }

    void Update()
    {
        if (controller_ is null || model is null || model.animator is null) {
            return;
        }
        time_ += Time::DeltaTime();
        if (time_ >= length_) {
            time_ -= length_;
        }
        string next = held_;
        if (cycle) {
            for (uint i = 0; i < starts_.length(); ++i) {
                if (time_ >= starts_[i]) {
                    next = clips_[i];
                }
            }
        }
        if (next != clip_) {
            clip_ = next;
            const bool loops = clip_ == "Walk" || clip_ == "Run" || clip_ == "Idle";
            model.animator.SwitchWithBlend(clip_, 0.12f, loops);
        }

        float target = 0.0f;
        if (clip_ == "Walk") { target = 1.4f; }
        if (clip_ == "Run") { target = 4.2f; }
        if (clip_ == "Dash") { target = 9.0f; }
        const float step = 30.0f * Time::DeltaTime();
        speed_ += Clamp(target - speed_, -step, step);

        // 円に沿って進み、進む向きへ体を回す
        Vector3 away = owner.transform.position - center_;
        away.y = 0.0f;
        const float distance = Max(Length(away), 0.001f);
        away = away / distance;
        const Vector3 along = Vector3(away.z, 0.0f, -away.x);
        const Vector3 pull = away * (radius - distance) * 2.0f;
        const float yaw = atan2(along.x, along.z);
        owner.transform.rotation = Vector3(0.0f, yaw, 0.0f);
        controller_.SimpleMove(along * speed_ + pull);
    }
}
