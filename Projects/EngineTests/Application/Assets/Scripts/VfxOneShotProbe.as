using namespace CoreEngine;

// 一発のエフェクトの試験：決まった間隔で範囲の中のばらばらの位置に出し、1 秒ごとに動く物へ付けて出す
[DisplayName("試験：一発のエフェクト")]
class VfxOneShotProbe : ScriptComponent
{
    [Asset("VisualEffect")] [Tooltip("出すエフェクト")]
    string effect = "Application/Assets/Effects/Vfx_Pop.vfx";

    [Tooltip("出す間隔 [s]")]
    float interval = 0.1f;

    [Tooltip("出す範囲の半分の幅 [m]")]
    float spread = 4.0f;

    [Tooltip("付けて出す相手の名前")]
    string attachTarget = "Runner";

    private RandomStream@ random_;
    private float timer_ = 0.0f;
    private float attachTimer_ = 0.0f;
    private float logTimer_ = 0.0f;
    private int played_ = 0;
    private int failed_ = 0;

    void Start()
    {
        @random_ = RandomStream(12345);
    }

    // 出す間隔を変える（命令の口の script.call から呼ぶ）
    void SetInterval(float seconds)
    {
        interval = seconds;
    }

    void Update()
    {
        const float dt = Time::DeltaTime();
        const Vector3 center = owner.transform.position;

        timer_ += dt;
        while (interval > 0.0f && timer_ >= interval) {
            timer_ -= interval;
            const Vector3 position = center + Vector3(random_.Uniform(-spread, spread), random_.Uniform(0.3f, 2.0f),
                                                      random_.Uniform(-spread * 0.5f, spread * 0.5f));
            GameObject@ fx = VisualEffects::Play(effect, position);
            if (fx is null) {
                ++failed_;
            } else {
                ++played_;
            }
        }

        attachTimer_ += dt;
        if (attachTimer_ >= 1.0f) {
            attachTimer_ -= 1.0f;
            GameObject@ target = owner.FindObject(attachTarget);
            if (target !is null) {
                VisualEffects::PlayAttached(effect, target);
            }
        }

        logTimer_ += dt;
        if (logTimer_ >= 2.0f) {
            logTimer_ -= 2.0f;
            Log("VfxOneShotProbe: 出した " + played_ + " 回・出せなかった " + failed_ + " 回");
        }
    }
}
