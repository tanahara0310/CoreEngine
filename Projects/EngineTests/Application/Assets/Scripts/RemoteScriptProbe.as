using namespace CoreEngine;

// 命令の口の script.call と Test:: の試験：呼ばれた関数を Console と画面に出す。
// 再生して 30 フレーム目に、自分の関数の結果を Test::Check で確かめて Test::Done を出す
[DisplayName("試験：命令の口のスクリプト呼び出し")]
class RemoteScriptProbe : ScriptComponent
{
    [Tooltip("Add の結果に足す値")]
    int bonus = 0;

    private GameObject@ target_;
    private UIText@ status_;
    private int frame_ = 0;
    private int calls_ = 0;
    private string last_ = "なし";

    void Start()
    {
        @target_ = owner.FindObject("Target");
        @status_ = owner.FindObject("Status").uiText;
        Log("RemoteScriptProbe: 始めました");
    }

    void Update()
    {
        ++frame_;
        if (frame_ == 30) {
            Test::Check(Add(2, 3) == 5 + bonus, "Add(2, 3) が 5 + bonus を返す");
            Test::Check(Greet("試験") == "こんにちは、試験", "Greet が名前を入れて返す");
            Test::Done();
        }
        if (status_ !is null) {
            status_.text = "呼ばれた回数 " + calls_ + "\n最後に呼ばれた関数 " + last_ + "\nbonus " + bonus;
        }
    }

    int Add(int a, int b)
    {
        Called("Add(" + a + ", " + b + ")");
        return a + b + bonus;
    }

    string Greet(const string &in name)
    {
        Called("Greet(" + name + ")");
        return "こんにちは、" + name;
    }

    float Half(float value)
    {
        Called("Half(" + formatFloat(value, "", 0, 2) + ")");
        return value * 0.5f;
    }

    bool IsBonusSet()
    {
        Called("IsBonusSet()");
        return bonus != 0;
    }

    void SetBonus(int value)
    {
        Called("SetBonus(" + value + ")");
        bonus = value;
    }

    void MoveTarget(float x)
    {
        Called("MoveTarget(" + formatFloat(x, "", 0, 2) + ")");
        if (target_ !is null) {
            Vector3 position = target_.transform.position;
            position.x = x;
            target_.transform.position = position;
        }
    }

    // 範囲の外を読んで例外を起こす（script.call が失敗を返すかの確かめ）
    int Broken()
    {
        Called("Broken()");
        array<int> empty;
        return empty[3];
    }

    int CallCount()
    {
        return calls_;
    }

    private void Called(const string &in what)
    {
        ++calls_;
        last_ = what;
        Log("RemoteScriptProbe: " + what + " が呼ばれました");
    }
}

// クラスの外の関数（script.call で object を付けずに呼ぶ）
int RemoteScriptProbeTwice(int value)
{
    return value * 2;
}
