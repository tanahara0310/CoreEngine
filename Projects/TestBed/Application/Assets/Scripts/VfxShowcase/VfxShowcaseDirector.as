using namespace CoreEngine;

// 並べたエフェクトの場所をカメラで順に回り、着いたら一発のエフェクトを頭から流す
[DisplayName("見せ場：エフェクトを順に見せる")]
class VfxShowcaseDirector : ScriptComponent
{
    [Tooltip("次の場所へ動く時間 [s]")]
    float moveTime = 1.8f;

    [Tooltip("見せる時間に掛ける倍率")]
    float holdScale = 1.0f;

    [Tooltip("順に回る（切ると最初の場所に留まる）")]
    bool tour = true;

    private array<string> names_;
    private array<Vector3> eyes_;
    private array<Vector3> angles_;
    private array<float> replays_;
    private array<float> holds_;
    private GameObject@ camera_;
    private int index_ = 0;
    private float timer_ = 0.0f;
    private float replayTimer_ = 0.0f;
    private bool moving_ = false;
    private Vector3 fromPos_;
    private Vector3 fromRot_;
    private float elapsed_ = 0.0f;

    // 場所の名前・カメラの位置（場所から）・カメラの向き・流し直す間隔（0 ならループ）・見せる時間
    void AddStation(const string&in name, const Vector3&in eye, const Vector3&in angle, float replay, float hold)
    {
        names_.insertLast(name);
        eyes_.insertLast(eye);
        angles_.insertLast(angle);
        replays_.insertLast(replay);
        holds_.insertLast(hold);
    }

    void Start()
    {
        AddStation("Bonfire", Vector3(0.00f, 1.55f, -4.40f), Vector3(0.10f, 0.00f, 0.0f), 0.0f, 7.0f);
        AddStation("ChantAura", Vector3(0.00f, 2.00f, -5.40f), Vector3(0.10f, 0.00f, 0.0f), 0.0f, 7.0f);
        AddStation("SummonCircle", Vector3(0.00f, 4.60f, -7.80f), Vector3(0.40f, 0.00f, 0.0f), 7.2f, 7.0f);
        AddStation("FlamePillar", Vector3(0.00f, 2.60f, -10.50f), Vector3(-0.06f, 0.00f, 0.0f), 5.8f, 5.5f);
        AddStation("LightningStrike", Vector3(0.00f, 2.40f, -10.50f), Vector3(-0.14f, 0.00f, 0.0f), 4.2f, 8.4f);
        @camera_ = owner.FindObject("MainCamera");
        Arrive(0);
        Place(1.0f);
    }

    // 指定の場所へすぐ移り、そこに留まる
    void Show(int index)
    {
        tour = false;
        Arrive(index);
        Place(1.0f);
    }

    // 順に回るのを始め直す
    void Tour()
    {
        tour = true;
        Arrive(index_);
        Place(1.0f);
    }

    // 最初の場所から回り直す
    void Restart()
    {
        tour = true;
        elapsed_ = 0.0f;
        Arrive(0);
        Place(1.0f);
    }

    // 時間の速さを変える（1 で通常・小さくするとスローで見られる）
    void SetSpeed(float scale)
    {
        Time::SetTimeScale(scale);
    }

    // 回り始めてからの時間 [s]（時間の速さを掛けた時間）
    float Elapsed()
    {
        return elapsed_;
    }

    Vector3 StationPosition(int index)
    {
        GameObject@ station = owner.FindObject(names_[index]);
        if (station is null) {
            return Vector3(0.0f, 0.0f, 0.0f);
        }
        return station.transform.position;
    }

    void Arrive(int index)
    {
        index_ = index;
        timer_ = 0.0f;
        moving_ = false;
        Replay();
    }

    void Replay()
    {
        replayTimer_ = 0.0f;
        if (replays_[index_] <= 0.0f) {
            return;
        }
        GameObject@ station = owner.FindObject(names_[index_]);
        if (station is null) {
            return;
        }
        VisualEffect@ effect = station.visualEffect;
        if (effect !is null) {
            effect.Restart();
        }
    }

    // t（0〜1）で今の場所の目の位置へ寄せる
    void Place(float t)
    {
        if (camera_ is null) {
            return;
        }
        Vector3 pos = StationPosition(index_) + eyes_[index_];
        Vector3 rot = angles_[index_];
        if (t < 1.0f) {
            float s = t * t * (3.0f - 2.0f * t);
            pos = fromPos_ + (pos - fromPos_) * s;
            rot = fromRot_ + (rot - fromRot_) * s;
        }
        camera_.transform.position = pos;
        camera_.transform.rotation = rot;
    }

    void Update()
    {
        float dt = Time::DeltaTime();
        elapsed_ += dt;
        timer_ += dt;
        replayTimer_ += dt;
        if (moving_) {
            float t = Clamp(timer_ / moveTime, 0.0f, 1.0f);
            Place(t);
            if (t >= 1.0f) {
                Arrive(index_);
            }
            return;
        }
        if (replays_[index_] > 0.0f && replayTimer_ >= replays_[index_]) {
            Replay();
        }
        if (tour && timer_ >= holds_[index_] * holdScale && camera_ !is null) {
            fromPos_ = camera_.transform.position;
            fromRot_ = camera_.transform.rotation;
            index_ = (index_ + 1) % int(names_.length());
            timer_ = 0.0f;
            moving_ = true;
        }
    }
}
