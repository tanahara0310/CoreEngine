using namespace CoreEngine;

// 雨の強さと濡れ具合が時間で変わる試験：始めると、次の順に確かめて Test::Check に記録し、最後に Test::Done を出す。
//  1. 乾いた所から始めて雨を強くすると、強さが渡した秒数で変わり、濡れが増える
//  2. 雨を止めると、濡れがゆっくり減る（水たまりは道より後まで残る）
//  3. SetWetness で濡れをすぐ変えられる
// 終わった後は、降る → 止む → 乾くを繰り返す（撮るときの画面）
[DisplayName("試験：雨の時間")]
class RainWeatherProbe : ScriptComponent
{
    [Tooltip("時間の進み方の倍率（濡れるのと乾くのを早回しにする）")]
    float timeScale = 20.0f;

    [Tooltip("繰り返すときの、降る秒数")]
    float rainSeconds = 8.0f;

    [Tooltip("繰り返すときの、乾くのを待つ秒数")]
    float drySeconds = 20.0f;

    private int step_ = 0;
    private float wait_ = 0.0f;
    private float wetness_ = 0.0f;

    void Start()
    {
        CVar::SetFloat("r.Rain.TimeScale", timeScale);
        Rain::SetWetness(0.0f, 0.0f);
        Rain::SetAmount(0.0f);
    }

    void Update()
    {
        wait_ -= Time::DeltaTime();
        if (wait_ > 0.0f) {
            return;
        }
        switch (step_) {
        case 0:
            Test::Check(Rain::GetAmount() == 0.0f, "止ませた雨の強さは 0");
            Test::Check(Rain::GetWetness() == 0.0f, "始めは乾いている");
            Rain::SetAmount(1.0f, 2.0f);
            Next(1.0f);
            break;
        case 1:
            Test::Check(abs(Rain::GetAmount() - 0.5f) < 0.1f, "2 秒で強くする雨は、1 秒後に半分の強さ");
            Next(2.0f);
            break;
        case 2:
            Test::Check(Rain::GetAmount() == 1.0f, "2 秒を過ぎると、渡した強さになる");
            Test::Check(Rain::GetWetness() == 1.0f, "強い雨に当たり続けると、濡れきる");
            Rain::SetAmount(0.0f, 0.5f);
            Next(3.0f);
            break;
        case 3:
            wetness_ = Rain::GetWetness();
            Test::Check(Rain::GetAmount() == 0.0f, "雨が止む");
            Test::Check(wetness_ > 0.2f && wetness_ < 0.95f, "止んだ後、濡れがゆっくり減る");
            Rain::SetWetness(0.3f, 1.0f);
            Test::Check(abs(Rain::GetWetness() - 0.3f) < 0.001f, "SetWetness で、濡れがすぐ変わる");
            Next(0.5f);
            break;
        case 4:
            Test::Check(Rain::GetWetness() < 0.3f, "そこからまた乾いていく");
            Test::Done();
            Rain::SetWetness(0.0f, 0.0f);
            Next(1.0f);
            break;
        case 5:
            Rain::SetAmount(1.0f, 1.5f);
            Next(rainSeconds);
            break;
        case 6:
            Rain::SetAmount(0.0f, 1.0f);
            wait_ = drySeconds;
            step_ = 5;
            break;
        }
    }

    private void Next(float seconds)
    {
        step_ += 1;
        wait_ = seconds;
    }
}
