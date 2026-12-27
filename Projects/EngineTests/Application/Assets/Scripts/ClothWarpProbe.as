using namespace CoreEngine;

// 決まった間隔で、2 か所の間を瞬間移動し、布を最初の形へ戻す
[DisplayName("試験：瞬間移動して布を戻す")]
class ClothWarpProbe : ScriptComponent
{
    [ObjectRef] [Tooltip("部品「布」の付いた子")]
    GameObject@ clothObject;

    [Tooltip("もう 1 か所までの距離 [m]")]
    float distance = 1.2f;

    [Range(0.5f, 10.0f)] [Tooltip("瞬間移動する間隔 [s]")]
    float interval = 3.0f;

    [Tooltip("移した後に、布を最初の形へ戻す（外すと、なびいた形のまま運ばれる）")]
    bool resetShape = true;

    private float time_ = 0.0f;
    private float side_ = 1.0f;

    void Update()
    {
        time_ += Time::DeltaTime();
        if (time_ >= interval) {
            Warp();
        }
    }

    // 1 回瞬間移動する（試験からも呼ぶ）
    void Warp()
    {
        time_ = 0.0f;
        owner.transform.position = owner.transform.position + Vector3(distance * side_, 0.0f, 0.0f);
        side_ = -side_;
        if (resetShape && clothObject !is null) {
            clothObject.cloth.ResetShape();
        }
    }
}
