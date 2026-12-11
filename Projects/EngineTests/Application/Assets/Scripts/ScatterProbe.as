using namespace CoreEngine;

// 大量配置の試験：区画ごとに束ねた当たりに、レイと転がる球が当たるかを確かめる。
// 始めて少し待ってから、球ごとに +X へ水平のレイを撃ち、大量配置の当たり（ScatterCollision_）に当たる列を探す。
// 列は、通り道の地面が球の下 clearance より低く、球の幅の中に当たりより手前の物が無いものだけを選ぶ。
// 見つけた列の始まりに球を置き、重力を切ってレイと同じ高さを +X へまっすぐ進ませる。
// checkSeconds 秒の間、球の中心から当たった点までのいちばん近い距離を控え、
// 球が当たりまで届くことと、球の半径から 15cm 以上近づかない（当たりの面を突き抜けない）ことを Test::Check で確かめて Test::Done を出す。
// View は命令の口の script.call から呼び、球の列を斜め後ろから撮る構図にする
[DisplayName("試験：大量配置の当たり")]
class ScatterProbe : ScriptComponent
{
    [Tooltip("列を探し始めるまでの秒数")]
    float searchSeconds = 0.5f;

    [Tooltip("転がし始めるまでの秒数")]
    float pushSeconds = 1.5f;

    [Tooltip("確かめるまでの秒数")]
    float checkSeconds = 8.0f;

    [Tooltip("転がす速さ [m/s]")]
    float pushSpeed = 5.0f;

    [Tooltip("球の半径 [m]")]
    float ballRadius = 0.5f;

    [Tooltip("球を置く X [m]")]
    float startX = -30.0f;

    [Tooltip("列を探し始める Z [m]")]
    float searchStartZ = -30.0f;

    [Tooltip("列を探す間隔 [m]")]
    float searchStep = 0.7f;

    [Tooltip("当たりを探す距離 [m]")]
    float searchDistance = 25.0f;

    [Tooltip("当たりまでの距離の下限 [m]（転がり始めてから当たるまでの助走）")]
    float minRunUp = 3.0f;

    [Tooltip("球の下と地面の間をあける高さ [m]")]
    float clearance = 0.3f;

    private Terrain@ terrain_;
    private array<GameObject@> balls_;
    private array<Vector3> hits_;
    private array<float> closest_;
    private float time_ = 0.0f;
    private bool searched_ = false;
    private bool pushed_ = false;
    private bool done_ = false;

    void Start()
    {
        GameObject@ ground = owner.FindObject("Terrain");
        if (ground !is null) {
            @terrain_ = ground.terrain;
        }
        array<string> names = { "Ball_A", "Ball_B", "Ball_C" };
        for (uint i = 0; i < names.length(); ++i) {
            GameObject@ ball = owner.FindObject(names[i]);
            if (ball !is null) {
                balls_.insertLast(ball);
            }
        }
        Log("ScatterProbe: 球 " + balls_.length() + " 個");
    }

    void Update()
    {
        if (done_) {
            return;
        }
        time_ += Time::DeltaTime();
        if (!searched_) {
            if (time_ >= searchSeconds) {
                searched_ = true;
                Search();
            }
            return;
        }
        if (!pushed_ && time_ >= pushSeconds) {
            pushed_ = true;
            for (uint i = 0; i < hits_.length(); ++i) {
                balls_[i].rigidbody.velocity = Vector3(pushSpeed, 0.0f, 0.0f);
            }
        }
        for (uint i = 0; i < hits_.length(); ++i) {
            closest_[i] = Min(closest_[i], Length(balls_[i].transform.position - hits_[i]));
        }
        if (time_ < checkSeconds) {
            return;
        }
        done_ = true;
        Test::Check(hits_.length() == balls_.length(), "球の数だけ、大量配置の当たりに当たる列が見つかる（" + hits_.length() + " / " + balls_.length() + "）");
        for (uint i = 0; i < hits_.length(); ++i) {
            Test::Check(closest_[i] < ballRadius + 0.6f, balls_[i].name + " が当たりまで届く（中心から当たった点まで いちばん近くで " + Meters(closest_[i]) + "）");
            Test::Check(closest_[i] > ballRadius - 0.15f, balls_[i].name + " が当たりの面を 15cm 以上突き抜けない（中心から当たった点まで いちばん近くで " + Meters(closest_[i]) + "）");
        }
        Test::Done();
    }

    // 球ごとに、+X へ撃ったレイが大量配置の当たりに当たる列を探し、球をその列の始まりに置く
    private void Search()
    {
        float z = searchStartZ;
        for (uint i = 0; i < balls_.length(); ++i) {
            bool found = false;
            for (int tries = 0; tries < 200 && !found; ++tries, z += searchStep) {
                Vector3 origin = Vector3(startX, Height(startX, z) + ballRadius + clearance, z);
                RaycastHit@ hit = Physics::Raycast(origin, Vector3(1.0f, 0.0f, 0.0f), searchDistance);
                if (hit is null || hit.gameObject.name.findFirst("ScatterCollision_") != 0 || hit.distance < minRunUp
                    || !PathIsClear(origin, hit.distance) || !WidthIsClear(origin, hit.distance)) {
                    continue;
                }
                balls_[i].transform.position = origin;
                balls_[i].rigidbody.useGravity = false;
                balls_[i].rigidbody.velocity = Vector3(0.0f, 0.0f, 0.0f);
                hits_.insertLast(hit.point);
                closest_.insertLast(1000.0f);
                Log("ScatterProbe: " + balls_[i].name + " は Z " + formatFloat(z, "", 0, 1) + " の列・" + hit.gameObject.name
                    + " に " + Meters(hit.distance) + " 先で当たる");
                found = true;
                z += 3.0f;
            }
            if (!found) {
                Log("ScatterProbe: " + balls_[i].name + " の列が見つからない");
                break;
            }
        }
    }

    // 構図を変える。index 番目の球の列を、当たった点の斜め後ろから撮る
    void View(int index)
    {
        GameObject@ camera = owner.FindObject("MainCamera");
        if (camera is null || index < 0 || uint(index) >= hits_.length()) {
            return;
        }
        Vector3 target = hits_[index];
        Vector3 position = Vector3(target.x - 7.0f, 0.0f, target.z - 5.0f);
        position.y = Height(position.x, position.z) + 3.5f;
        Vector3 d = target - position;
        float horizontal = sqrt(d.x * d.x + d.z * d.z);
        camera.transform.position = position;
        camera.transform.rotation = Vector3(atan2(-d.y, horizontal), atan2(d.x, d.z), 0.0f);
        Log("ScatterProbe: 構図 " + index);
    }

    // 時間の進みを変える（撮るときにゆっくり転がす）
    void Slow(float scale)
    {
        Time::SetTimeScale(scale);
        Log("ScatterProbe: 時間の倍率 " + formatFloat(scale, "", 0, 2));
    }

    // 始まりから距離 distance までの地面が、球の下より低いか
    private bool PathIsClear(const Vector3 &in origin, float distance)
    {
        for (float t = 0.0f; t <= distance; t += 0.25f) {
            if (Height(origin.x + t, origin.z) > origin.y - ballRadius - 0.05f) {
                return false;
            }
        }
        return true;
    }

    // 中心から上下左右に半径ぶんずらしたレイが、当たりより 0.3m 以上手前で何かに当たらないか
    private bool WidthIsClear(const Vector3 &in origin, float distance)
    {
        array<Vector3> offsets = { Vector3(0.0f, 0.0f, ballRadius), Vector3(0.0f, 0.0f, -ballRadius),
            Vector3(0.0f, ballRadius, 0.0f), Vector3(0.0f, -ballRadius * 0.9f, 0.0f) };
        for (uint i = 0; i < offsets.length(); ++i) {
            RaycastHit@ side = Physics::Raycast(origin + offsets[i], Vector3(1.0f, 0.0f, 0.0f), distance);
            if (side !is null && side.distance < distance - 0.3f) {
                return false;
            }
        }
        return true;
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
