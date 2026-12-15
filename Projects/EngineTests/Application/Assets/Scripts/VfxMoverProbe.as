using namespace CoreEngine;

// 置いた位置を中心に、水平な円（vertical なら縦の円）を描いて動かす
[DisplayName("試験：円を描いて動く")]
class VfxMoverProbe : ScriptComponent
{
    [Tooltip("円の半径 [m]")]
    float radius = 1.0f;

    [Tooltip("進む速さ [m/s]（負なら逆回り）")]
    float speed = 2.0f;

    [Tooltip("縦の円（XY 平面）で回す")]
    bool vertical = false;

    private Vector3 center_;
    private float angle_ = 0.0f;

    void Start()
    {
        center_ = owner.transform.position;
    }

    void Update()
    {
        if (radius <= 0.0f) {
            return;
        }
        angle_ += speed / radius * Time::DeltaTime();
        const float a = cos(angle_) * radius;
        const float b = sin(angle_) * radius;
        owner.transform.position = center_ + (vertical ? Vector3(a, b, 0.0f) : Vector3(a, 0.0f, b));
    }
}
