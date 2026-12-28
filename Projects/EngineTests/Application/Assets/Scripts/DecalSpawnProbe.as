using namespace CoreEngine;

// ゲームの途中でデカールを貼る試験：始めると、次の順に確かめて Test::Check に記録し、最後に Test::Done を出す。
//  1. 奥の壁へレイを撃って、当たった所に 300 枚を貼る。256 枚（r.Decal.MaxSpawned）で止まり、古い物から消える
//  2. 番号を渡すと 1 枚だけ消える。知らない番号と、無いファイルは断られる
//  3. 秒数を渡した物は、その秒数で消える
//  4. 往復する箱に貼った物は、箱と一緒に動く。箱を消すと一緒に消える
//  5. 全部消すと 0 枚になる
// 終わった後は、壁に的の形で貼り直し、箱に貼って往復を続ける（撮るときの画面）
[DisplayName("試験：途中で貼るデカール")]
class DecalSpawnProbe : ScriptComponent
{
    [Tooltip("1 フレームに撃つ数")]
    int shotsPerFrame = 10;

    [Tooltip("箱が往復する幅 [m]")]
    float moveWidth = 2.0f;

    private string mark_ = "Application/Assets/Decals/Decal_Cells.decal";
    private string crack_ = "Application/Assets/Decals/Decal_Crack.decal";
    private GameObject@ mover_;
    private GameObject@ victim_;
    private Vector3 moverStart_;
    private int step_ = 0;
    private int shots_ = 0;
    private int limit_ = 0;
    private int lastId_ = 0;
    private float wait_ = 0.0f;
    private float time_ = 0.0f;

    void Start()
    {
        @mover_ = owner.FindObject("Mover");
        @victim_ = owner.FindObject("Victim");
        moverStart_ = mover_.transform.position;
        limit_ = CVar::GetInt("r.Decal.MaxSpawned");
    }

    void Update()
    {
        time_ += Time::DeltaTime();
        mover_.transform.position = moverStart_ + Vector3(sin(time_ * 1.5f) * moveWidth, 0.0f, 0.0f);
        mover_.transform.rotation = Vector3(0.0f, time_ * 0.6f, 0.0f);

        wait_ -= Time::DeltaTime();
        if (wait_ > 0.0f) {
            return;
        }
        switch (step_) {
        case 0: ShootWall(); break;
        case 1: CheckLimit(); break;
        case 2: CheckRemove(); break;
        case 3: CheckTimed(); break;
        case 4: CheckAttached(); break;
        case 5: CheckVictim(); break;
        case 6: CheckClear(); break;
        case 7: Decorate(); break;
        default: break;
        }
    }

    /// 奥の壁の決まった並びへレイを撃ち、当たった所に貼る
    private void ShootWall()
    {
        for (int i = 0; i < shotsPerFrame && shots_ < 300; ++i, ++shots_) {
            const float x = -4.75f + 0.5f * (shots_ % 20);
            const float y = 0.5f + 0.25f * (shots_ / 20);
            lastId_ = ShootAt(Vector3(x, y, 0.0f), Vector3(0.0f, 0.0f, 1.0f), mark_, 0.3f);
        }
        if (shots_ >= 300) {
            Next(1.0f);
        }
    }

    /// レイを撃って、当たった面に貼る（当たらなければ 0）
    private int ShootAt(const Vector3 &in origin, const Vector3 &in direction, const string &in path, float size)
    {
        RaycastHit@ hit = Physics::Raycast(origin, direction, 20.0f);
        if (hit is null) {
            return 0;
        }
        return Decals::Spawn(path, hit.point, hit.normal, size);
    }

    private void CheckLimit()
    {
        Test::Check(lastId_ != 0, "壁に貼れて、番号が返る");
        Test::Check(Decals::GetCount() == limit_, "300 枚貼っても " + limit_ + " 枚で止まる（" + Decals::GetCount() + "）");
        Next(0.0f);
    }

    private void CheckRemove()
    {
        Test::Check(Decals::Remove(lastId_), "番号で 1 枚を消せる");
        Test::Check(Decals::GetCount() == limit_ - 1, "消した分だけ減る");
        Test::Check(!Decals::Remove(-5), "知らない番号は断られる");
        Test::Check(Decals::Spawn("Application/Assets/Decals/NoSuchFile.decal", Vector3(), Vector3(0.0f, 1.0f, 0.0f)) == 0,
            "無いファイルは貼れない");
        for (int i = 0; i < 5; ++i) {
            Decals::Spawn(crack_, Vector3(-2.0f + i, 0.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f), 0.8f, 1.0f);
        }
        Next(0.4f);
    }

    private void CheckTimed()
    {
        if (shots_ == 300) {
            Test::Check(Decals::GetCount() == limit_, "秒数つきの 5 枚を足すと、上限まで古い物が消える");
            shots_ = 0;
            wait_ = 1.0f;
            return;
        }
        Test::Check(Decals::GetCount() == limit_ - 5, "1 秒たつと、秒数つきの 5 枚だけ消える（" + Decals::GetCount() + "）");
        Decals::Clear();
        StickToBox(mover_);
        StickToBox(victim_);
        Next(0.5f);
    }

    /// 箱の手前の面と上の面に貼る
    private void StickToBox(GameObject@ box)
    {
        const Vector3 center = box.transform.position;
        RaycastHit@ front = Physics::Raycast(center + Vector3(0.0f, 0.0f, -4.0f), Vector3(0.0f, 0.0f, 1.0f), 10.0f);
        if (front !is null) {
            Decals::SpawnAttached(crack_, front.point, front.normal, box, 0.9f);
        }
        RaycastHit@ top = Physics::Raycast(center + Vector3(0.0f, 4.0f, 0.0f), Vector3(0.0f, -1.0f, 0.0f), 10.0f);
        if (top !is null) {
            Decals::SpawnAttached(mark_, top.point, top.normal, box, 0.6f);
        }
    }

    private void CheckAttached()
    {
        Test::Check(Decals::GetCount() == 4, "2 つの箱に 2 枚ずつ貼れる（" + Decals::GetCount() + "）");
        victim_.Destroy();
        Next(0.3f);
    }

    private void CheckVictim()
    {
        Test::Check(Decals::GetCount() == 2, "箱を消すと、付いていた 2 枚も消える（" + Decals::GetCount() + "）");
        Next(0.0f);
    }

    private void CheckClear()
    {
        Decals::Clear();
        Test::Check(Decals::GetCount() == 0, "全部消すと 0 枚になる");
        Next(0.2f);
    }

    /// 壁に輪の形で貼り、箱にも貼る
    private void Decorate()
    {
        for (int ring = 0; ring < 4; ++ring) {
            const int count = 1 + ring * 8;
            for (int i = 0; i < count; ++i) {
                const float angle = 6.2831853f * i / count;
                const Vector3 offset(cos(angle) * 0.45f * ring, sin(angle) * 0.45f * ring, 0.0f);
                ShootAt(Vector3(0.0f, 2.4f, 0.0f) + offset, Vector3(0.0f, 0.0f, 1.0f), mark_, 0.35f);
            }
        }
        StickToBox(mover_);
        Test::Done();
        Next(0.0f);
    }

    private void Next(float seconds)
    {
        ++step_;
        wait_ = seconds;
    }
}
