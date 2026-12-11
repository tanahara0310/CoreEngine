using namespace CoreEngine;

// 地形の試験：落とした球が地形を突き抜けずに地面に乗るかを確かめる。
// 再生して checkSeconds 秒の間、球ごとに地面から球の表面までの距離（地面の傾きに沿って測る）のいちばん小さい値を控え、
// checkSeconds 秒目に、球の中心が地面の下へ行かないこと・rollSeconds 秒からのめり込みが 10cm より小さいこと・
// 地面に乗っていることを Test::Check で確かめて Test::Done を出す。
// View・Sun は命令の口の script.call から呼び、撮る構図と太陽の向きを変える
[DisplayName("試験：地形")]
class TerrainProbe : ScriptComponent
{
    [Tooltip("確かめるまでの秒数")]
    float checkSeconds = 12.0f;

    [Tooltip("転がっている間のめり込みを測り始める秒数（落ちて当たった瞬間のめり込みを数えない）")]
    float rollSeconds = 7.0f;

    [Tooltip("球の半径 [m]")]
    float ballRadius = 2.0f;

    private Terrain@ terrain_;
    private array<GameObject@> balls_;
    private array<float> lowest_;
    private array<float> lowestRolling_;
    private float time_ = 0.0f;
    private bool done_ = false;

    void Start()
    {
        GameObject@ ground = owner.FindObject("Terrain");
        if (ground !is null) {
            @terrain_ = ground.terrain;
        }
        array<string> names = { "Ball_A", "Ball_B", "Ball_C", "Ball_D" };
        for (uint i = 0; i < names.length(); ++i) {
            GameObject@ ball = owner.FindObject(names[i]);
            if (ball !is null) {
                balls_.insertLast(ball);
                lowest_.insertLast(1000.0f);
                lowestRolling_.insertLast(1000.0f);
            }
        }
        Log("TerrainProbe: 球 " + balls_.length() + " 個・原点の地面の高さ " + Meters(Height(0.0f, 0.0f)));
    }

    void Update()
    {
        if (terrain_ is null || done_) {
            return;
        }
        time_ += Time::DeltaTime();
        for (uint i = 0; i < balls_.length(); ++i) {
            float gap = Gap(balls_[i]);
            lowest_[i] = Min(lowest_[i], gap);
            if (time_ >= rollSeconds) {
                lowestRolling_[i] = Min(lowestRolling_[i], gap);
            }
        }
        if (time_ < checkSeconds) {
            return;
        }
        done_ = true;
        for (uint i = 0; i < balls_.length(); ++i) {
            float now = Gap(balls_[i]);
            Test::Check(lowest_[i] > -ballRadius, balls_[i].name + " の中心が地面の下へ行かない（いちばん低い所 " + Meters(lowest_[i]) + "）");
            Test::Check(lowestRolling_[i] > -0.1f, balls_[i].name + " が転がっている間に 10cm 以上めり込まない（いちばん低い所 " + Meters(lowestRolling_[i]) + "）");
            Test::Check(abs(now) < 0.15f, balls_[i].name + " が地面に乗っている（今 " + Meters(now) + "）");
        }
        Test::Done();
    }

    // 構図を変える。0 見下ろし・1 地平線・2 地面の近く・3 真上
    void View(int preset)
    {
        GameObject@ camera = owner.FindObject("MainCamera");
        if (camera is null) {
            return;
        }
        Vector3 position;
        Vector3 rotation;
        if (preset == 1) {
            position = Vector3(0.0f, Height(0.0f, -450.0f) + 12.0f, -450.0f);
            rotation = Vector3(0.03f, 0.0f, 0.0f);
        } else if (preset == 2) {
            position = Vector3(-60.0f, Height(-60.0f, -120.0f) + 3.0f, -120.0f);
            rotation = Vector3(0.1f, 0.5f, 0.0f);
        } else if (preset == 3) {
            position = Vector3(0.0f, 900.0f, 0.0f);
            rotation = Vector3(1.5607f, 0.0f, 0.0f);
        } else {
            position = Vector3(0.0f, 110.0f, -170.0f);
            rotation = Vector3(0.38f, 0.0f, 0.0f);
        }
        camera.transform.position = position;
        camera.transform.rotation = rotation;
        Log("TerrainProbe: 構図 " + preset);
    }

    // 太陽の向きを変える。高さと方位は度（方位は +Z から +X へ回す）
    void Sun(float elevationDeg, float azimuthDeg)
    {
        GameObject@ sun = owner.FindObject("Sun");
        if (sun is null) {
            return;
        }
        float elevation = elevationDeg * 3.14159265f / 180.0f;
        float azimuth = azimuthDeg * 3.14159265f / 180.0f;
        sun.light.direction = Vector3(-cos(elevation) * sin(azimuth), -sin(elevation), -cos(elevation) * cos(azimuth));
        Log("TerrainProbe: 太陽 高さ " + formatFloat(elevationDeg, "", 0, 1) + " 度・方位 " + formatFloat(azimuthDeg, "", 0, 1) + " 度");
    }

    // 真上から下へレイを撃ち、当たった物と高さを地面の高さと並べて返す
    string Ray(float x, float z)
    {
        RaycastHit@ hit = Physics::Raycast(Vector3(x, 1000.0f, z), Vector3(0.0f, -1.0f, 0.0f), 3000.0f);
        string text = "(" + formatFloat(x, "", 0, 1) + ", " + formatFloat(z, "", 0, 1) + ") 地面 " + Meters(Height(x, z)) + "・レイ ";
        if (hit is null) {
            text += "当たらない";
        } else {
            text += hit.gameObject.name + " " + Meters(hit.point.y);
        }
        Log("TerrainProbe: " + text);
        return text;
    }

    private float Height(float x, float z)
    {
        return terrain_ is null ? 0.0f : terrain_.GetHeight(x, z);
    }

    // 球の表面から地面までの距離。地面の傾きの向きに測る（負ならめり込み）
    private float Gap(GameObject@ ball)
    {
        Vector3 p = ball.transform.position;
        float h = Height(p.x, p.z);
        float step = 0.5f;
        float dx = (Height(p.x + step, p.z) - Height(p.x - step, p.z)) / (2.0f * step);
        float dz = (Height(p.x, p.z + step) - Height(p.x, p.z - step)) / (2.0f * step);
        Vector3 normal = Normalize(Vector3(-dx, 1.0f, -dz));
        return (p.y - h) * normal.y - ballRadius;
    }

    private string Meters(float value)
    {
        return formatFloat(value, "", 0, 3) + " m";
    }
}
