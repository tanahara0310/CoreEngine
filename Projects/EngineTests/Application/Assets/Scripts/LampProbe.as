using namespace CoreEngine;

// 照り返しの試験：ランプを点けたり消したりする（照り返しが追いつくかを見る）
[DisplayName("試験：点いたり消えたりするランプ")]
class LampProbe : ScriptComponent
{
    [Tooltip("点滅の間隔 [秒]（0 で点けたまま）")]
    float blinkSeconds = 0.0f;

    private float elapsed_ = 0.0f;

    void Update()
    {
        if (blinkSeconds <= 0.0f) {
            return;
        }
        elapsed_ += Time::DeltaTime();
        if (elapsed_ < blinkSeconds) {
            return;
        }
        elapsed_ = 0.0f;
        Light@ light;
        if (owner.GetComponent(@light)) {
            light.enabled = !light.enabled;
        }
    }

    void SetOn(bool on)
    {
        blinkSeconds = 0.0f;
        Light@ light;
        if (owner.GetComponent(@light)) {
            light.enabled = on;
        }
        Log("LampProbe: " + owner.name + (on ? " を点けた" : " を消した"));
    }
}
