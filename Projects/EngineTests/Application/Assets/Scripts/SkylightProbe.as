using namespace CoreEngine;

// 照り返しの試験：天井の穴の蓋を出し入れする
[DisplayName("試験：天窓")]
class SkylightProbe : ScriptComponent
{
    [Tooltip("天井の穴をふさぐ物の名前")]
    string lidName = "Ceiling_Lid";

    [Tooltip("天井の穴を開けておく")]
    bool open = true;

    private GameObject@ lid_;

    void Start()
    {
        @lid_ = owner.FindObject(lidName);
        if (lid_ is null) {
            Warn("SkylightProbe: 蓋 " + lidName + " が見つかりません");
        }
        ApplyLid();
    }

    void SetOpen(bool value)
    {
        open = value;
        ApplyLid();
        Log("SkylightProbe: 天井の穴 " + (value ? "開" : "閉"));
    }

    private void ApplyLid()
    {
        if (lid_ !is null) {
            lid_.active = !open;
        }
    }
}
