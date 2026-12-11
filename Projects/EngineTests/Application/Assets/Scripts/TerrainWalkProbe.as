using namespace CoreEngine;

// 地形の当たりの試験：キャラ（カプセル）が区画の境をまたいで歩き、剛体の球が区画の境を転がって越えるかを確かめる。
// 地形は 257 × 257 のサンプル（間隔 1m）で、区画は 128 マスごと。地形の真ん中（原点）が 4 つの区画の角になり、x = 0 と z = 0 が境。
// 道を順に歩き、道ごとに足と地面の高さの差・接地が切れたフレーム・進んだ距離を測る。境の前後 borderWidth m では、
// 接地が切れないことと、足が地面から浮かないことを Test::Check で確かめる。球は境を越えるまでに地面へめり込まないかを見る。
// 全部の道を歩き終えたら Test::Done を出す。目印の柱（BorderPost_*）は境の上に立てる
class TerrainWalkRun
{
    string name;
    float x;
    float z;
    float dirX;
    float dirZ;
    float distance;
    float speed;
    int borderAxis;     // 0 なら x = 0、1 なら z = 0、2 なら両方の境を見る

    TerrainWalkRun() {}
    TerrainWalkRun(const string &in n, float px, float pz, float dx, float dz, float d, float s, int axis)
    {
        name = n;
        x = px;
        z = pz;
        const float length = sqrt(dx * dx + dz * dz);
        dirX = dx / length;
        dirZ = dz / length;
        distance = d;
        speed = s;
        borderAxis = axis;
    }
}

[DisplayName("試験：地形の当たり")]
class TerrainWalkProbe : ScriptComponent
{
    [Tooltip("境の前後のこの幅 [m] で、接地と浮きを見る")]
    float borderWidth = 1.5f;

    [Tooltip("足が地面から浮いてよい高さ [m]（斜面でカプセルの丸い底が浮く分を含む）")]
    float floatLimit = 0.15f;

    [Tooltip("球を転がす速さ [m/s]")]
    float ballSpeed = 8.0f;

    [Tooltip("球の半径 [m]")]
    float ballRadius = 1.0f;

    [Tooltip("球が境をこの距離 [m] 越えるまで、めり込みと跳ねを見る")]
    float ballWatchDistance = 20.0f;

    private Terrain@ terrain_;
    private CharacterController@ controller_;
    private GameObject@ camera_;
    private array<TerrainWalkRun@> runs_;
    private array<GameObject@> balls_;
    private array<float> ballLowest_;
    private array<float> ballHighestNearBorder_;
    private array<float> ballFarthestX_;

    private int phase_ = 0;     // 0 地形を待つ・1 歩く・2 終わり
    private int runIndex_ = 0;
    private float runTime_ = 0.0f;
    private float time_ = 0.0f;
    private bool ballsPushed_ = false;
    private float cameraYaw_ = 0.0f;

    private float lowest_;
    private float highest_;
    private float borderHighest_;
    private int airborneFrames_;
    private int borderAirborneFrames_;
    private int borderFrames_;

    void Start()
    {
        GameObject@ ground = owner.FindObject("Terrain");
        if (ground !is null) {
            @terrain_ = ground.terrain;
        }
        @controller_ = owner.characterController;
        @camera_ = owner.FindObject("MainCamera");

        runs_.insertLast(TerrainWalkRun("x = 0 の境を +X へ歩く", -14.0f, 10.0f, 1.0f, 0.0f, 28.0f, 3.0f, 0));
        runs_.insertLast(TerrainWalkRun("z = 0 の境を +Z へ歩く", -10.0f, -14.0f, 0.0f, 1.0f, 28.0f, 3.0f, 1));
        runs_.insertLast(TerrainWalkRun("4 つの区画の角を斜めに歩く", -10.0f, -10.0f, 1.0f, 1.0f, 28.0f, 3.0f, 2));
        runs_.insertLast(TerrainWalkRun("x = 0 の境を -X へ走る", 14.0f, -20.0f, -1.0f, 0.0f, 28.0f, 6.0f, 0));

        for (int i = 1; i <= 8; ++i) {
            GameObject@ post = owner.FindObject("BorderPost_" + i);
            if (post !is null) {
                const Vector3 p = post.transform.position;
                post.transform.position = Vector3(p.x, Height(p.x, p.z) + post.transform.scale.y * 0.5f, p.z);
            }
        }
        array<string> names = { "Ball_A", "Ball_B" };
        for (uint i = 0; i < names.length(); ++i) {
            GameObject@ ball = owner.FindObject(names[i]);
            if (ball is null) {
                continue;
            }
            const Vector3 p = ball.transform.position;
            ball.transform.position = Vector3(p.x, Height(p.x, p.z) + ballRadius + 0.05f, p.z);
            balls_.insertLast(ball);
            ballLowest_.insertLast(1000.0f);
            ballHighestNearBorder_.insertLast(-1000.0f);
            ballFarthestX_.insertLast(-1000.0f);
        }
        Log("TerrainWalkProbe: 道 " + runs_.length() + " 本・球 " + balls_.length() + " 個・原点の地面 " + Meters(Height(0.0f, 0.0f)));
    }

    void Update()
    {
        if (terrain_ is null || controller_ is null) {
            return;
        }
        time_ += Time::DeltaTime();
        if (phase_ == 0) {
            if (time_ < 0.5f) {
                controller_.SimpleMove(Vector3(0.0f, 0.0f, 0.0f));
                return;
            }
            BeginRun();
            phase_ = 1;
        }
        UpdateBalls();
        if (phase_ == 1) {
            StepRun();
        } else {
            controller_.SimpleMove(Vector3(0.0f, 0.0f, 0.0f));
        }
        UpdateCamera();
        UpdateAnimator();
    }

    // ===== 歩く =====

    private void BeginRun()
    {
        TerrainWalkRun@ run = runs_[runIndex_];
        owner.transform.position = Vector3(run.x, Height(run.x, run.z) + 0.05f, run.z);
        owner.transform.rotation = Vector3(0.0f, atan2(run.dirX, run.dirZ), 0.0f);
        controller_.velocity = Vector3(0.0f, 0.0f, 0.0f);
        runTime_ = 0.0f;
        lowest_ = 1000.0f;
        highest_ = -1000.0f;
        borderHighest_ = -1000.0f;
        airborneFrames_ = 0;
        borderAirborneFrames_ = 0;
        borderFrames_ = 0;
    }

    private void StepRun()
    {
        TerrainWalkRun@ run = runs_[runIndex_];
        const float settle = 0.4f;
        runTime_ += Time::DeltaTime();
        if (runTime_ < settle) {
            controller_.SimpleMove(Vector3(0.0f, 0.0f, 0.0f));
            return;
        }
        controller_.SimpleMove(Vector3(run.dirX, 0.0f, run.dirZ) * run.speed);

        const Vector3 p = owner.transform.position;
        const float gap = p.y - Height(p.x, p.z);
        const bool grounded = controller_.grounded;
        if (runTime_ >= settle + 0.2f) {
            lowest_ = Min(lowest_, gap);
            highest_ = Max(highest_, gap);
            if (!grounded) {
                ++airborneFrames_;
            }
            if (NearBorder(run, p)) {
                ++borderFrames_;
                borderHighest_ = Max(borderHighest_, gap);
                if (!grounded) {
                    ++borderAirborneFrames_;
                }
            }
        }

        const float walked = (p.x - run.x) * run.dirX + (p.z - run.z) * run.dirZ;
        const float limit = run.distance / run.speed + 3.0f;
        if (walked < run.distance && runTime_ < settle + limit) {
            return;
        }
        Report(run, walked);
        ++runIndex_;
        if (runIndex_ < int(runs_.length())) {
            BeginRun();
            return;
        }
        ReportBalls();
        Test::Done();
        phase_ = 2;
    }

    private bool NearBorder(TerrainWalkRun@ run, const Vector3 &in p)
    {
        const bool nearX = abs(p.x) < borderWidth;
        const bool nearZ = abs(p.z) < borderWidth;
        if (run.borderAxis == 0) {
            return nearX;
        }
        if (run.borderAxis == 1) {
            return nearZ;
        }
        return nearX || nearZ;
    }

    private void Report(TerrainWalkRun@ run, float walked)
    {
        Log("TerrainWalkProbe: " + run.name + "：進んだ " + Meters(walked) + "・足と地面の差 " + Meters(lowest_) + "〜" + Meters(highest_)
            + "・接地が切れたフレーム " + airborneFrames_ + "・境の前後のフレーム " + borderFrames_);
        Test::Check(walked >= run.distance * 0.95f, run.name + "：境で止まらずに進む（" + Meters(walked) + " / " + Meters(run.distance) + "）");
        Test::Check(borderFrames_ > 0 && borderAirborneFrames_ == 0,
            run.name + "：境の前後 " + Meters(borderWidth) + " で接地が切れない（切れたフレーム " + borderAirborneFrames_ + " / " + borderFrames_ + "）");
        Test::Check(borderHighest_ < floatLimit, run.name + "：境の前後で足が浮かない（いちばん高い所 " + Meters(borderHighest_) + "）");
        Test::Check(lowest_ > -0.05f, run.name + "：足が地面にめり込まない（いちばん低い所 " + Meters(lowest_) + "）");
    }

    // ===== 球 =====

    private void UpdateBalls()
    {
        if (!ballsPushed_ && time_ >= 1.0f) {
            ballsPushed_ = true;
            for (uint i = 0; i < balls_.length(); ++i) {
                if (balls_[i].rigidbody !is null) {
                    balls_[i].rigidbody.velocity = Vector3(ballSpeed, 0.0f, 0.0f);
                }
            }
        }
        if (!ballsPushed_) {
            return;
        }
        for (uint i = 0; i < balls_.length(); ++i) {
            const Vector3 p = balls_[i].transform.position;
            // 境を越えて ballWatchDistance m 進んだら測らない
            if (ballFarthestX_[i] > ballWatchDistance) {
                continue;
            }
            const float gap = Gap(p);
            ballLowest_[i] = Min(ballLowest_[i], gap);
            ballFarthestX_[i] = Max(ballFarthestX_[i], p.x);
            if (abs(p.x) < borderWidth) {
                ballHighestNearBorder_[i] = Max(ballHighestNearBorder_[i], gap);
            }
        }
    }

    private void ReportBalls()
    {
        for (uint i = 0; i < balls_.length(); ++i) {
            const string name = balls_[i].name;
            Log("TerrainWalkProbe: " + name + "：地面との差 " + Meters(ballLowest_[i]) + "〜（境で）" + Meters(ballHighestNearBorder_[i])
                + "・いちばん先の x " + Meters(ballFarthestX_[i]));
            Test::Check(ballFarthestX_[i] > borderWidth, name + " が x = 0 の境を越える（いちばん先の x " + Meters(ballFarthestX_[i]) + "）");
            Test::Check(ballLowest_[i] > -0.1f, name + " が転がる間に 10cm 以上めり込まない（いちばん低い所 " + Meters(ballLowest_[i]) + "）");
            Test::Check(ballHighestNearBorder_[i] < 0.3f, name + " が境で跳ねない（境の前後でいちばん浮いた所 " + Meters(ballHighestNearBorder_[i]) + "）");
        }
    }

    // 球の表面から地面までの距離。地面の傾きの向きに測る（負ならめり込み）
    private float Gap(const Vector3 &in p)
    {
        const float h = Height(p.x, p.z);
        const float step = 0.5f;
        const float dx = (Height(p.x + step, p.z) - Height(p.x - step, p.z)) / (2.0f * step);
        const float dz = (Height(p.x, p.z + step) - Height(p.x, p.z - step)) / (2.0f * step);
        const Vector3 normal = Normalize(Vector3(-dx, 1.0f, -dz));
        return (p.y - h) * normal.y - ballRadius;
    }

    // ===== 見た目 =====

    private void UpdateCamera()
    {
        if (camera_ is null) {
            return;
        }
        if (phase_ == 1) {
            TerrainWalkRun@ run = runs_[runIndex_];
            cameraYaw_ = atan2(run.dirX, run.dirZ);
        }
        const Vector3 target = owner.transform.position;
        camera_.transform.position = target + Vector3(-sin(cameraYaw_) * 7.0f, 3.8f, -cos(cameraYaw_) * 7.0f);
        camera_.transform.rotation = Vector3(0.38f, cameraYaw_, 0.0f);
    }

    private void UpdateAnimator()
    {
        Animator@ animator = owner.animator;
        if (animator is null) {
            return;
        }
        const Vector3 velocity = controller_.velocity;
        animator.SetFloat("Speed", sqrt(velocity.x * velocity.x + velocity.z * velocity.z));
        animator.SetBool("Grounded", controller_.grounded);
    }

    private float Height(float x, float z)
    {
        return terrain_ is null ? 0.0f : terrain_.GetHeight(x, z);
    }

    private string Meters(float value)
    {
        return formatFloat(value, "", 0, 3) + " m";
    }
}
