using namespace CoreEngine;

// 影を落とすライトを 1 灯ずつ順に消して点け直す試験。
// 1 周ごとに、部品を無効にする消し方と、オブジェクトを止める消し方を入れ替える。
// 決めた回数だけ消したら Point_Gone を取り除く（同じ種類で後に並ぶ Point_Stay の番号がずれる）
[DisplayName("試験：影を落とすライトの入り切り")]
class LightSwitchProbe : ScriptComponent
{
    [Tooltip("点けておくフレーム数")]
    int onFrames = 7;

    [Tooltip("消しておくフレーム数")]
    int offFrames = 8;

    [Tooltip("Point_Gone を取り除くまでに消す回数")]
    int removeAfter = 8;

    private array<string> names_ = { "Point_Switch", "Spot_Switch", "Area_Switch", "Sun_Switch" };
    private array<GameObject@> lights_;
    private int wait_ = 0;
    private int turn_ = 0;
    private bool off_ = false;

    void Start()
    {
        for (uint i = 0; i < names_.length(); ++i) {
            lights_.insertLast(owner.FindObject(names_[i]));
        }
        wait_ = onFrames;
    }

    void Update()
    {
        --wait_;
        // ほかのライトの入り切りと重ならない、点けている間の途中で取り除く
        if (turn_ == removeAfter && !off_ && wait_ == 3) {
            owner.FindObject("Point_Gone").Destroy();
            Log("LightSwitchProbe: Point_Gone を取り除いた");
        }
        if (wait_ > 0) {
            return;
        }
        const int count = int(lights_.length());
        const int target = turn_ % count;
        const bool useActive = (turn_ / count) % 2 == 1;
        off_ = !off_;
        Switch(lights_[target], useActive, !off_);
        if (off_) {
            wait_ = offFrames;
            Log("LightSwitchProbe: " + names_[target] + " を消した（" + (useActive ? "オブジェクト" : "部品") + "）");
            return;
        }

        // 1 周ごとに 1 フレーム延ばし、決まった間隔で撮った絵にも、どのライトの消えた瞬間も写るようにする
        ++turn_;
        wait_ = onFrames + (turn_ % count == 0 ? 1 : 0);
    }

    private void Switch(GameObject@ object, bool useActive, bool on)
    {
        if (useActive) {
            object.active = on;
            return;
        }
        Light@ light;
        if (object.GetComponent(@light)) {
            light.enabled = on;
        }
    }
}
