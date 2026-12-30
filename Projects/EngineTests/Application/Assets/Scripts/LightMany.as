using namespace CoreEngine;

// 大量のライトの試験：始めたときに、床の上へ count 個のライトを升目に少しずらして並べる。
// 位置・色・届く距離は seed から決まり、何度始めても同じ並びになる。
// 1 フレームに kPerFrame 個ずつ置く。
// Rebuild と SetMove は命令の口の script.call から呼び、数を変えて並べ直したり、動かしたりする
const int kPerFrame = 500;

[DisplayName("試験：大量のライト")]
class LightMany : ScriptComponent
{
    [Tooltip("並べる数")]
    int count = 1000;

    [Tooltip("並びを決める数")]
    int seed = 1;

    [Tooltip("0 = 点光源・スポット・エリアを混ぜる、1 = 点光源だけ、2 = スポットだけ、3 = エリアだけ")]
    int kinds = 0;

    [Tooltip("ライトを小さく回して動かす")]
    bool move = false;

    private array<GameObject@> lights_;
    private array<Vector3> homes_;
    private uint state_ = 0;
    private float time_ = 0.0f;
    private int next_ = 0;
    private int columns_ = 1;
    private int rows_ = 1;

    void Start()
    {
        Rebuild(count);
    }

    void Update()
    {
        PlaceSome();
        if (!move) {
            return;
        }
        time_ += Time::DeltaTime();
        for (uint i = 0; i < lights_.length(); ++i) {
            const float phase = time_ * 1.5f + float(i) * 0.7f;
            lights_[i].transform.position = homes_[i] + Vector3(sin(phase), 0.0f, cos(phase)) * 0.8f;
        }
    }

    void SetMove(bool on)
    {
        move = on;
    }

    void Rebuild(int newCount)
    {
        for (uint i = 0; i < lights_.length(); ++i) {
            if (lights_[i] !is null) {
                lights_[i].Destroy();
            }
        }
        lights_.resize(0);
        homes_.resize(0);
        count = newCount;
        state_ = uint(seed) * 2654435761 + 1;
        columns_ = int(sqrt(float(count) * 1.4f)) + 1;
        rows_ = (count + columns_ - 1) / columns_;
        next_ = 0;
    }

    private void PlaceSome()
    {
        if (next_ >= count) {
            return;
        }
        const int last = next_ + kPerFrame < count ? next_ + kPerFrame : count;
        for (; next_ < last; ++next_) {
            Place(next_, next_ % columns_, next_ / columns_, columns_, rows_);
        }
        if (next_ >= count) {
            Log("LightMany: " + lights_.length() + " 個を並べました");
        }
    }

    /// 0 以上 1 未満の値
    private float Next()
    {
        state_ = state_ * 1664525 + 1013904223;
        return float(state_ >> 8) / 16777216.0f;
    }

    private float Range(float from, float to)
    {
        return from + (to - from) * Next();
    }

    private void Place(int index, int column, int row, int columns, int rows)
    {
        const float x = -30.0f + 60.0f * (float(column) + Range(0.2f, 0.8f)) / float(columns);
        const float z = -18.0f + 43.0f * (float(row) + Range(0.2f, 0.8f)) / float(rows);
        const Vector3 position(x, Range(0.8f, 2.2f), z);
        const float hue = Next() * 6.0f;
        const float reach = Range(2.5f, 4.0f);

        GameObject@ object = owner.InstantiatePrefab("Application/Assets/Prefabs/ManyLight.prefab", "Many_" + index);
        if (object is null) {
            return;
        }
        object.transform.position = position;
        Light@ light;
        if (!object.GetComponent(@light)) {
            return;
        }
        const int kind = kinds == 0 ? index % 3 + 1 : kinds;
        light.type = kind;
        light.range = reach;
        light.color = Vector4(Ramp(hue), Ramp(hue + 4.0f), Ramp(hue + 2.0f), 1.0f);
        light.direction = Vector3(0.0f, -1.0f, 0.0f);
        light.areaWidth = 0.8f;
        light.areaHeight = 0.4f;
        light.innerConeAngleDeg = 30.0f;
        light.outerConeAngleDeg = 50.0f;
        light.intensity = kind == 3 ? 200000.0f : 120000.0f;
        lights_.insertLast(object);
        homes_.insertLast(position);
    }

    /// 色相の 1 成分（0〜6 で 1 周。明るい側を 1、暗い側を 0.15 にする）
    private float Ramp(float h)
    {
        const float t = h - 6.0f * floor(h / 6.0f);
        const float v = t < 1.0f ? t : t < 3.0f ? 1.0f : t < 4.0f ? 4.0f - t : 0.0f;
        return 0.15f + 0.85f * v;
    }
}
