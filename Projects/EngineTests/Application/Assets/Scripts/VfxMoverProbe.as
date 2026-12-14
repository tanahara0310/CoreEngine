using namespace CoreEngine;

// 置いた位置を中心に、水平な円を描いて動かす
[DisplayName("試験：円を描いて動く")]
class VfxMoverProbe : ScriptComponent
{
    [Tooltip("円の半径 [m]")]
    float radius = 1.0f;

    [Tooltip("進む速さ [m/s]")]
    float speed = 2.0f;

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
        owner.transform.position = center_ + Vector3(cos(angle_) * radius, 0.0f, sin(angle_) * radius);
    }
}
